#ifndef SDOS_XHCI_VENDOR_DEVICE_H
#define SDOS_XHCI_VENDOR_DEVICE_H
#if defined(SDOS_BOOT_NO_HID) || defined(SDOS_BOOT_HID_SMALL) || defined(SDOS_BOOT_USB_RETAINED)
/* BOOT2-linked builds keep the original single-device transport. */
#include "vendor_device_v1.h"
static int vendor_event(const struct XhciTrb* event) {(void)event;return 0;}
static inline void vendor_port_changed(u32 port) {(void)port;}
#else
/* Native runtime class transport for vendor-class (FF) and CDC data (0A)
   interfaces: the RTS5129 card reader, USB serial adapters, ...

   Also every USB disk besides the boot disk (open_storage).

   Up to VENDOR_DEVICES devices at once, each with its own slot, rings and
   DMA. Never borrow the boot disk's slot, EP0, transfer rings or DMA
   payload. Bulk IN can be polled (bulk_poll): the IN TD stays queued between
   polls and its completion is captured from every event loop of the driver
   through vendor_event(), so an idle serial port never stalls the system. */
#define VENDOR_DEVICES 8U
#define VENDOR_TRBS 16U
#define VENDOR_DMA_BYTES 4096U
#define VENDOR_MAX_DCI 31U
#define VENDOR_MATCH_ID 0
#define VENDOR_MATCH_ANY 1
#define VENDOR_DESCRIBE 2
#define VENDOR_MATCH_STORAGE 3
struct XhciVendorDevice {
    struct XhciTrb ep0_trbs[VENDOR_TRBS] __attribute__((aligned(256)));
    struct XhciTrb in_trbs[VENDOR_TRBS] __attribute__((aligned(256)));
    struct XhciTrb out_trbs[VENDOR_TRBS] __attribute__((aligned(256)));
    struct XhciRing ep0, in, out;
    struct UsbDeviceInfo info;
    u32 slot, mps, in_mps, out_mps;
    int ready, broken, by_port;
    u8 device_class, interface_class, comm_interface;
    u32 in_trb, in_actual, in_offset, in_code;
    int in_pending, in_done;
};
/* valid: descriptor read; configured: interfaces known (a VID/PID probe that
   did not match stops before reading the configuration). */
struct VendorPortCache {u8 valid, configured, failed, storage, device_class, interface_class, comm_interface; u16 vendor, product;};
static struct XhciVendorDevice g_vendors[VENDOR_DEVICES];
static u8 g_vendor_context[VENDOR_DEVICES][(VENDOR_MAX_DCI+1)*64] __attribute__((aligned(4096)));
static u8 g_vendor_input[VENDOR_DEVICES][4096] __attribute__((aligned(4096)));
static u8 g_vendor_dma[VENDOR_DEVICES][VENDOR_DMA_BYTES] __attribute__((aligned(4096)));
static u8 g_vendor_in_dma[VENDOR_DEVICES][VENDOR_DMA_BYTES] __attribute__((aligned(4096)));
static struct VendorPortCache g_vendor_ports[256];
static int g_vendor_inside, g_vendor_quarantined;
static const char* g_vendor_saved_error;

static u32 vendor_index(const struct XhciVendorDevice* v) {return (u32)(v-g_vendors);}
static struct XhciVendorDevice* vendor_device(u32 handle) {
    return handle>=1U&&handle<=VENDOR_DEVICES?&g_vendors[handle-1U]:0;
}
static int vendor_is_storage(const struct XhciVendorDevice* v) {return v->interface_class==USB_CLASS_MASS_STORAGE;}
/* The HID scan acknowledges changes of all ports: what was known is outdated. */
static void vendor_port_changed(u32 port) {g_vendor_ports[port&255U].valid=0;}
static int vendor_storage_interface(const u8* d) {
    return d[5]==USB_CLASS_MASS_STORAGE && d[6]==USB_MSC_SUBCLASS_SCSI && d[7]==USB_MSC_PROTOCOL_BULK_ONLY;
}
static int vendor_port_owned(u32 port) {
    for(u32 i=0;i<VENDOR_DEVICES;i++)
        if(g_vendors[i].slot && g_vendors[i].info.location==port)return 1;
    return 0;
}
static struct XhciVendorDevice* vendor_on_port(u32 port) {
    for(u32 i=0;i<VENDOR_DEVICES;i++)
        if(g_vendors[i].ready && g_vendors[i].info.location==port)return &g_vendors[i];
    return 0;
}
static struct XhciVendorDevice* vendor_free_device(void) {
    for(u32 i=0;i<VENDOR_DEVICES;i++)if(!g_vendors[i].slot && !g_vendors[i].ready)return &g_vendors[i];
    return 0;
}
static int vendor_busy(void) {
    return !g_controller_ready || g_sync_active || xhci_hid_busy() || g_vendor_inside || g_vendor_quarantined;
}
static void vendor_enter(void) {g_vendor_inside=1;g_sync_active++;g_vendor_saved_error=g_error_stage;}
static void vendor_leave(void) {g_error_stage=g_vendor_saved_error;g_sync_active--;g_vendor_inside=0;}

static int vendor_command(struct XhciVendorDevice* v,u32 type,u32 dci,u32 address) {
    struct XhciTrb command={address,0,0,
        (type<<TRB_TYPE_SHIFT)|(v->slot<<24)|(dci<<16)};
    return submit_command(&command,0);
}
static int vendor_present_device(struct XhciVendorDevice* v) {
    if(!v || !v->ready || v->broken || !g_controller_ready)return 0;
    u32 status=mmio_read32(g_operational,0x400+(v->info.location-1)*16);
    /* A reconnect is a different USB address lifetime, even on the same port. */
    if((status&(XHCI_PORT_CCS|XHCI_PORT_PED))!=(XHCI_PORT_CCS|XHCI_PORT_PED) ||
       (status&(1U<<17))) {v->broken=1;return 0;}
    return 1;
}
static int vendor_present(u32 handle) {return vendor_present_device(vendor_device(handle));}
static void vendor_retire(struct XhciVendorDevice* v) {
    v->ready=0;
    if(v->slot) {
        if(!vendor_command(v,10,0,0)) {
            /* A timed-out Disable Slot may still own every buffer below. */
            g_vendor_quarantined=1;v->broken=1;return;
        }
        g_dcbaa[v->slot]=0;
    }
    memory_set(v,0,sizeof(*v));
}
static int vendor_control_inner(struct XhciVendorDevice* v,u8 type,u8 request,u16 value,u16 index,void* data,u16 bytes) {
    u8* dma=g_vendor_dma[vendor_index(v)];
    if(v->broken || g_vendor_quarantined || !v->slot ||
       bytes>VENDOR_DMA_BYTES || (bytes&&!data))return -1;
    if(bytes&&!(type&0x80))memory_copy(dma,data,bytes);
    struct UsbSetup setup={type,request,value,index,bytes};
    if(!xhci_control_on(v->slot,&v->ep0,&setup,dma,bytes)) {
        v->broken=1;return -1;
    }
    if(g_control_actual>bytes){v->broken=1;return -1;}
    if(bytes&&(type&0x80))memory_copy(data,dma,g_control_actual);
    return (int)g_control_actual;
}
/* Selects the first alternate-0 vendor interface (or CDC data interface, unless
   a VID/PID was asked for; or only a disk) with exactly one bulk IN and one
   bulk OUT endpoint. */
static int vendor_endpoints(struct XhciVendorDevice* v,const u8* b,u32 size,int mode) {
    int any_class=mode!=VENDOR_MATCH_ID;
    u32 cursor=0,expected=0,seen=0;int selected=0,active=0;
    u8 last_comm=0xff;
    v->info.bulk_in=v->info.bulk_out=0;
    if(size<9 || b[0]!=9 || b[1]!=2 || !b[5] ||
       (b[2]|((u32)b[3]<<8))!=size)return 0;
    while(cursor+2<=size) {
        u32 n=b[cursor],type=b[cursor+1];
        if(n<2 || n>size-cursor)return 0;
        const u8* d=b+cursor;
        if(type==4) {
            if(n<9)return 0;
            if(active && seen!=expected)return 0;
            active=0;
            if(d[5]==2)last_comm=d[2];
            if(!selected && d[3]==0 && (mode==VENDOR_MATCH_STORAGE ? vendor_storage_interface(d) :
                                        (d[5]==255 || (any_class && d[5]==0x0a)))) {
                selected=active=1;expected=d[4];seen=0;
                v->info.interface_number=d[2];
                v->interface_class=d[5];
                v->comm_interface=d[5]==0x0a?last_comm:0xff;
            }
        } else if(type==5) {
            if(n<7)return 0;
            if(!active){cursor+=n;continue;}
            if(++seen>expected)return 0;
            if((d[3]&3)==2) {
                u32 mps=d[4]|((u32)d[5]<<8);
                if(!(d[2]&15) || (d[2]&0x70) || (d[2]&15U)*2U+((d[2]&128)?1U:0U)>VENDOR_MAX_DCI ||
                   (v->info.speed>=4 ? mps!=1024 : v->info.speed==3 ? mps!=512 :
                    (v->info.speed!=1 || (mps!=8 && mps!=16 && mps!=32 && mps!=64))))return 0;
                if(d[2]&128) {
                    if(v->info.bulk_in)return 0;
                    v->info.bulk_in=d[2];v->in_mps=mps;
                } else {
                    if(v->info.bulk_out)return 0;
                    v->info.bulk_out=d[2];v->out_mps=mps;
                }
            }
        }
        cursor+=n;
    }
    return cursor==size && (!active || seen==expected) && selected &&
        v->info.bulk_in && v->info.bulk_out;
}
static int vendor_enumerate(struct XhciVendorDevice* v,u32 port,u32 speed,u16 vendor,u16 product,int mode) {
    struct XhciTrb command={0,0,0,TRB_TYPE_ENABLE_SLOT<<TRB_TYPE_SHIFT};
    u8 descriptor[18],config[512];
    u32 index=vendor_index(v);
    u8* context=g_vendor_context[index];u8* input_context=g_vendor_input[index];
    struct VendorPortCache* cache=&g_vendor_ports[port&255U];
    memory_set(v,0,sizeof(*v));
    v->info.location=port;v->info.speed=speed;
    v->mps=speed>=4?512:speed==3?64:8;
    ring_init(&v->ep0,v->ep0_trbs,VENDOR_TRBS);
    if(!submit_command(&command,&v->slot)) {
        g_vendor_quarantined=1;return 0;
    }
    if(!v->slot || v->slot>XHCI_MAX_SLOTS) {
        v->slot=0;g_vendor_quarantined=1;return 0;
    }
    memory_set(context,0,sizeof(g_vendor_context[0]));
    memory_set(input_context,0,sizeof(g_vendor_input[0]));
    g_dcbaa[v->slot]=phys32(context);
    u32* control=(u32*)input_context;
    u32* slot=(u32*)(input_context+g_context_size);
    u32* ep0=(u32*)(input_context+2*g_context_size);
    control[1]=3;
    slot[0]=(speed<<20)|(1U<<27);slot[1]=port<<16;
    ep0[1]=(v->mps<<16)|(4U<<3)|(3U<<1);
    ep0[2]=phys32(v->ep0_trbs)|1;ep0[4]=8;
    if(!vendor_command(v,11,0,phys32(input_context)))return 0;
    delay_ms(10);
    if(vendor_control_inner(v,0x80,6,0x100,0,descriptor,8)!=8 || descriptor[1]!=1)return 0;
    u32 mps=speed>=4&&descriptor[7]==9?512:descriptor[7];
    if(speed>=4 ? mps!=512 : (mps!=8 && mps!=16 && mps!=32 && mps!=64) || (speed==3 && mps!=64))return 0;
    if(mps!=v->mps) {
        memory_set(input_context,0,sizeof(g_vendor_input[0]));control[1]=2;
        memory_copy(ep0,context+g_context_size,g_context_size);
        ep0[1]=(ep0[1]&0xffff)|(mps<<16);
        if(!vendor_command(v,13,0,phys32(input_context)))return 0;
        v->mps=mps;
    }
    if(vendor_control_inner(v,0x80,6,0x100,0,descriptor,18)!=18 || descriptor[0]!=18 ||
       descriptor[1]!=1)return 0;
    u16 found_vendor=descriptor[8]|((u16)descriptor[9]<<8);
    u16 found_product=descriptor[10]|((u16)descriptor[11]<<8);
    cache->valid=1;cache->configured=0;cache->failed=0;cache->storage=0;cache->vendor=found_vendor;cache->product=found_product;
    cache->device_class=descriptor[4];cache->interface_class=0;cache->comm_interface=0xff;
    if(mode==VENDOR_MATCH_ID && (found_vendor!=vendor || found_product!=product))return 0;
    if(vendor_control_inner(v,0x80,6,0x200,0,config,9)!=9)return 0;
    u32 total=config[2]|((u32)config[3]<<8);
    if(total>sizeof(config))cache->configured=1;   /* a camera, not a disk */
    if(total<9 || total>sizeof(config) ||
       vendor_control_inner(v,0x80,6,0x200,0,config,(u16)total)!=(int)total)return 0;
    int usable=vendor_endpoints(v,config,total,mode);
    cache->configured=1;
    for(u32 at=0;at+9<=total && config[at]>=2;at+=config[at])
        if(config[at+1]==4 && config[at]>=9 && vendor_storage_interface(config+at))cache->storage=1;
    if(usable){cache->interface_class=v->interface_class;cache->comm_interface=v->comm_interface;}
    else {
        /* For the port list: the first vendor/CDC data interface's class,
           else the first interface's class (storage, HID, hub, ...). */
        u8 first=0,comm=0xff;
        for(u32 at=0;at+9<=total && config[at]>=2;at+=config[at]) {
            if(config[at+1]!=4)continue;
            if(config[at+5]==2)comm=config[at+2];
            if(config[at+5]==0xff||config[at+5]==0x0a) {
                cache->interface_class=config[at+5];
                cache->comm_interface=config[at+5]==0x0a?comm:0xff;
                break;
            }
            if(!first)first=config[at+5];
        }
        if(!cache->interface_class)cache->interface_class=first;
    }
    if(mode==VENDOR_DESCRIBE || !usable)return mode==VENDOR_DESCRIBE;
    if(vendor_control_inner(v,0,9,config[5],0,0,0)!=0)return 0;
    ring_init(&v->in,v->in_trbs,VENDOR_TRBS);
    ring_init(&v->out,v->out_trbs,VENDOR_TRBS);
    u32 in=(v->info.bulk_in&15)*2+1,out=(v->info.bulk_out&15)*2;
    memory_set(input_context,0,sizeof(g_vendor_input[0]));
    control[1]=1|(1U<<in)|(1U<<out);
    memory_copy(slot,context,g_context_size);
    slot[0]=(slot[0]&~(31U<<27))|((in>out?in:out)<<27);
    u32* input=(u32*)(input_context+(in+1)*g_context_size);
    u32* output=(u32*)(input_context+(out+1)*g_context_size);
    input[1]=(v->in_mps<<16)|(6U<<3)|(3U<<1);
    input[2]=phys32(v->in_trbs)|1;input[4]=v->in_mps;
    output[1]=(v->out_mps<<16)|(2U<<3)|(3U<<1);
    output[2]=phys32(v->out_trbs)|1;output[4]=v->out_mps;
    if(!vendor_command(v,12,0,phys32(input_context)))return 0;
    v->device_class=descriptor[4];
    v->info.handle=index+1U;v->info.vendor=found_vendor;v->info.product=found_product;
    v->info.reserved=v->interface_class;
    v->ready=1;return 1;
}
static int vendor_port_available(u32 port) {
    return !(storage_port_reserved(port)||(g_status==USB_HOST_STATUS_MASS_STORAGE && port==g_port_id) ||
             xhci_hid_owns_port(port) || vendor_port_owned(port));
}
/* Resets an unclaimed root port; returns its speed (FS=1, HS=3) or 0. With
   super also SuperSpeed (4 and more), where only a reset that is asked for
   takes away the address that an earlier look at the device gave it. */
static u32 vendor_reset(u32 port,int super) {
    u32 old_port=g_port_id,old_speed=g_device_speed,old_attempt=g_enumeration_attempt;
    g_enumeration_attempt=0;
    int reset=xhci_reset_port(port,super);u32 speed=g_device_speed;
    g_port_id=old_port;g_device_speed=old_speed;g_enumeration_attempt=old_attempt;
    return reset && (speed==1 || speed==3 || (super && speed>=4)) ? speed : 0;
}
static int vendor_open(u16 vendor,u16 product,u32 index,struct UsbDeviceInfo* out) {
    if(!out || index || !vendor || !product)return 0;
    if(vendor_busy())return -1;
    for(u32 i=0;i<VENDOR_DEVICES;i++) {
        struct XhciVendorDevice* v=&g_vendors[i];
        if(v->ready && !v->by_port && v->info.vendor==vendor && v->info.product==product) {
            if(!vendor_present_device(v))return 0;
            *out=v->info;return 1;
        }
    }
    struct XhciVendorDevice* v=vendor_free_device();
    if(!v)return 0;
    vendor_enter();
    for(u32 port=1;port<=g_max_ports;port++) {
        if(!vendor_port_available(port))continue;
        if(!(mmio_read32(g_operational,0x400+(port-1)*16)&XHCI_PORT_CCS))continue;
        u32 speed=vendor_reset(port,0);
        if(!speed)continue;
        if(vendor_enumerate(v,port,speed,vendor,product,VENDOR_MATCH_ID))break;
        vendor_retire(v);if(g_vendor_quarantined)break;
    }
    vendor_leave();
    if(!v->ready)return g_vendor_quarantined?-1:0;
    *out=v->info;return 1;
}
static int vendor_open_port(u32 port,struct UsbDeviceInfo* out) {
    if(!out || !port || port>g_max_ports || port>255U)return 0;
    if(vendor_busy())return -1;
    struct XhciVendorDevice* v=vendor_on_port(port);
    if(v && vendor_present_device(v)) {
        if(vendor_is_storage(v))return 0;      /* a disk of the kernel */
        *out=v->info;return 1;
    }
    vendor_enter();
    if(v)vendor_retire(v);
    int result=0;
    v=vendor_free_device();
    if(v && !g_vendor_quarantined && vendor_port_available(port) &&
       (mmio_read32(g_operational,0x400+(port-1)*16)&XHCI_PORT_CCS)) {
        u32 speed=vendor_reset(port,0);
        if(speed && vendor_enumerate(v,port,speed,0,0,VENDOR_MATCH_ANY)) {
            v->by_port=1;*out=v->info;result=1;
        } else {
            if(!speed){g_vendor_ports[port].valid=1;g_vendor_ports[port].failed=1;}
            vendor_retire(v);
        }
    }
    vendor_leave();
    return result?1:(g_vendor_quarantined?-1:0);
}
static int vendor_connected(u32 port) {
    if(!g_controller_ready || !port || port>g_max_ports || port>255U)return -1;
    return (mmio_read32(g_operational,0x400+(port-1)*16)&XHCI_PORT_CCS)!=0;
}
static int vendor_open_storage(u32 port,struct UsbDeviceInfo* out) {
    int connected=vendor_connected(port);
    if(!out || connected<0)return 0;
    if(vendor_busy())return -1;
    struct XhciVendorDevice* v=vendor_on_port(port);
    if(v && vendor_present_device(v)) {
        if(!vendor_is_storage(v))return 0;
        *out=v->info;return 1;
    }
    struct VendorPortCache* cache=&g_vendor_ports[port];
    int result=0;
    vendor_enter();
    if(v){vendor_retire(v);cache->valid=0;}
    if(!connected)cache->valid=0;
    /* CSC: something else may have been plugged in since. */
    int known=cache->valid && cache->configured && !cache->storage &&
        !(mmio_read32(g_operational,0x400+(port-1)*16)&(1U<<17));
    v=vendor_free_device();
    for(u32 attempt=0;connected && !known && v && !result && attempt<2U &&
        !g_vendor_quarantined && vendor_port_available(port);attempt++) {
        u32 speed=vendor_reset(port,1);
        if(speed && vendor_enumerate(v,port,speed,0,0,VENDOR_MATCH_STORAGE)) {
            v->by_port=1;*out=v->info;result=1;
        } else {
            vendor_retire(v);
            if(!speed || (cache->valid && cache->configured && !cache->storage))break;
        }
    }
    vendor_leave();
    if(result)return 1;
    return g_vendor_quarantined || (connected && !known && cache->storage) ? -1 : 0;
}
static void vendor_close(u32 handle) {
    struct XhciVendorDevice* v=vendor_device(handle);
    if(!v || !v->slot || g_vendor_inside || g_sync_active || xhci_hid_busy())return;
    vendor_enter();vendor_retire(v);vendor_leave();
}
static int vendor_control(u32 handle,u8 type,u8 request,u16 value,u16 index,void* data,u16 bytes) {
    struct XhciVendorDevice* v=vendor_device(handle);
    if(vendor_busy() || !vendor_present_device(v))return -1;
    vendor_enter();
    int result=vendor_control_inner(v,type,request,value,index,data,bytes);
    vendor_leave();return result;
}
/* A disk refuses a command with a STALL and goes on after that. The same order
   as msc_clear_stall: stop the endpoint, tell the device, skip the transfer. */
static int vendor_clear_stall(struct XhciVendorDevice* v,struct XhciRing* ring,u8 endpoint) {
    u32 dci=(endpoint&15U)*2U+((endpoint&128U)?1U:0U);
    volatile u32* context=(volatile u32*)(g_vendor_context[vendor_index(v)]+dci*g_context_size);
    if((*context&7U)!=2U || !vendor_command(v,TRB_TYPE_RESET_ENDPOINT,dci,0))return 0;
    struct UsbSetup clear={0x02,1,0,endpoint,0};
    return xhci_control_on(v->slot,&v->ep0,&clear,0,0) &&
        vendor_command(v,TRB_TYPE_SET_DEQUEUE,dci,phys32(&ring->trbs[ring->enqueue])|ring->cycle);
}
static int vendor_bulk(u32 handle,u8 endpoint,void* data,u32 bytes) {
    struct XhciVendorDevice* v=vendor_device(handle);
    if(!v || !data || !bytes || bytes>VENDOR_DMA_BYTES || vendor_busy() ||
       !vendor_present_device(v) ||
       (endpoint!=v->info.bulk_in && endpoint!=v->info.bulk_out))return -1;
    int in=(endpoint&128)!=0;
    if(in && v->in_pending)return -1;   /* a polled read owns the IN ring */
    u8* dma=g_vendor_dma[vendor_index(v)];
    vendor_enter();
    struct XhciRing* ring=in?&v->in:&v->out;
    if(!in)memory_copy(dma,data,bytes);
    struct XhciTrb trb={phys32(dma),0,bytes,
        (TRB_TYPE_NORMAL<<TRB_TYPE_SHIFT)|TRB_IOC|(in?TRB_ISP:0)};
    u32 address=ring_push(ring,&trb),actual=0,dci=(endpoint&15)*2+(in?1:0);
    ring_doorbell(v->slot,dci);
    /* Like the boot disk: a drive may take long, and others go on meanwhile. */
    int storage=vendor_is_storage(v),stalled=0;
    g_pause_allowed=storage;
    int ok=wait_transfer(v->slot,dci,bytes,address,0,address,&actual);
    g_pause_allowed=0;
    if(!ok && storage && g_debug_transfer_completion==TRB_COMPLETION_STALL)stalled=vendor_clear_stall(v,ring,endpoint);
    if((!ok && !stalled) || actual>bytes){v->broken=1;ok=stalled=0;}
    if(ok&&in)memory_copy(data,dma,actual);
    vendor_leave();
    return ok?(int)actual:stalled?USB_BULK_STALL:-1;
}
/* Captures the completion of a queued polled IN TD from any event loop. */
static int vendor_event(const struct XhciTrb* event) {
    if(((event->control>>TRB_TYPE_SHIFT)&63U)!=TRB_TYPE_TRANSFER_EVENT)return 0;
    u32 slot=event->control>>24,dci=(event->control>>16)&31U;
    for(u32 i=0;i<VENDOR_DEVICES;i++) {
        struct XhciVendorDevice* v=&g_vendors[i];
        if(!v->in_pending || v->slot!=slot || dci!=(v->info.bulk_in&15U)*2U+1U)continue;
        if((event->control&4U) || event->parameter_high || event->parameter_low!=v->in_trb)return 1;
        u32 residual=event->status&0x00ffffffU;
        v->in_code=event->status>>24;
        v->in_actual=residual<=VENDOR_DMA_BYTES?VENDOR_DMA_BYTES-residual:0;
        v->in_done=1;
        return 1;
    }
    return 0;
}
static int vendor_bulk_poll(u32 handle,u8 endpoint,void* data,u32 bytes,u32 wait_ms) {
    struct XhciVendorDevice* v=vendor_device(handle);
    if(!v || !data || !bytes)return -1;
    if(!(endpoint&128))return vendor_bulk(handle,endpoint,data,bytes);
    if(endpoint!=v->info.bulk_in || !v->ready)return -1;
    if(v->in_offset<v->in_actual && !v->in_pending) {
        u32 n=v->in_actual-v->in_offset;if(n>bytes)n=bytes;
        memory_copy(data,g_vendor_in_dma[vendor_index(v)]+v->in_offset,n);
        v->in_offset+=n;return (int)n;
    }
    if(!vendor_present_device(v))return -1;
    if(vendor_busy())return 0;
    if(wait_ms>20U)wait_ms=20U;
    u32 dci=(endpoint&15U)*2U+1U;
    vendor_enter();
    if(!v->in_pending) {
        struct XhciTrb trb={phys32(g_vendor_in_dma[vendor_index(v)]),0,VENDOR_DMA_BYTES,
            (TRB_TYPE_NORMAL<<TRB_TYPE_SHIFT)|TRB_IOC|TRB_ISP};
        v->in_done=0;v->in_actual=v->in_offset=0;
        v->in_trb=ring_push(&v->in,&trb);v->in_pending=1;
        ring_doorbell(v->slot,dci);
    }
    for(u32 elapsed=0;;elapsed++) {
        struct XhciTrb event;
        /* Leave the storage owner's port notification for its own path. */
        for(u32 n=0;n<XHCI_EVENT_TRBS && !v->in_done && !hid_storage_change_pending() &&
            next_event(&event,1);n++)(void)xhci_hid_event(&event);
        if(v->in_done || elapsed>=wait_ms)break;
        delay_ms(1);
    }
    vendor_leave();
    if(!v->in_done)return 0;
    v->in_pending=0;v->in_done=0;
    if(v->in_code!=TRB_COMPLETION_SUCCESS && v->in_code!=TRB_COMPLETION_SHORT_PACKET) {
        v->broken=1;v->in_actual=v->in_offset=0;return -1;
    }
    u32 n=v->in_actual<bytes?v->in_actual:bytes;
    memory_copy(data,g_vendor_in_dma[vendor_index(v)],n);
    v->in_offset=n;
    return (int)n;
}
static int vendor_ports(struct UsbPortInfo* out,u32 max) {
    if(!out || !g_controller_ready)return 0;
    u32 count=0;
    for(u32 port=1;port<=g_max_ports && port<=255U && count<max;port++) {
        struct UsbPortInfo* p=&out[count++];
        memory_set(p,0,sizeof(*p));
        u32 status=mmio_read32(g_operational,0x400+(port-1)*16);
        struct VendorPortCache* cache=&g_vendor_ports[port];
        p->port=port;p->speed=(status>>10)&15U;p->comm_interface=0xff;
        if(!(status&XHCI_PORT_CCS)){cache->valid=0;p->owner=USB_PORT_EMPTY;continue;}
        struct XhciVendorDevice* v=vendor_on_port(port);
        if(v) {
            p->owner=vendor_is_storage(v)?USB_PORT_STORAGE:USB_PORT_OPEN;
            p->handle=vendor_is_storage(v)?0:v->info.handle;
            p->vendor=v->info.vendor;p->product=v->info.product;p->device_class=v->device_class;
            p->interface_class=v->interface_class;p->comm_interface=v->comm_interface;
            continue;
        }
        if(storage_port_reserved(port)||(g_status==USB_HOST_STATUS_MASS_STORAGE && port==g_port_id)) {
            p->owner=USB_PORT_STORAGE;continue;
        }
        if(xhci_hid_owns_port(port)){p->owner=USB_PORT_HID;continue;}
        if((!cache->valid || (!cache->configured && !cache->failed)) && !vendor_busy()) {
            /* Identify it once: reset, read descriptors, disable the slot. */
            struct XhciVendorDevice* d=vendor_free_device();
            if(d) {
                vendor_enter();
                u32 speed=vendor_reset(port,1);
                if(!speed || !vendor_enumerate(d,port,speed,0,0,VENDOR_DESCRIBE)) {
                    cache->valid=1;cache->failed=1;
                }
                vendor_retire(d);
                vendor_leave();
            }
        }
        p->owner=cache->valid&&!cache->failed?USB_PORT_FREE:USB_PORT_UNSUPPORTED;
        if(cache->valid) {
            p->vendor=cache->vendor;p->product=cache->product;p->device_class=cache->device_class;
            p->interface_class=cache->interface_class;p->comm_interface=cache->comm_interface;
        }
    }
    return (int)count;
}
const struct UsbDeviceHost* usb_device_host(void) {
    static const struct UsbDeviceHost host={USB_DEVICE_HOST_VERSION,sizeof(struct UsbDeviceHost),
        vendor_open,vendor_control,vendor_bulk,vendor_present,delay_ms,
        vendor_ports,vendor_open_port,vendor_bulk_poll,vendor_close,
        vendor_open_storage,vendor_connected};
    return &host;
}
#endif
#endif
