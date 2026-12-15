#ifndef SDOS_XHCI_VENDOR_DEVICE_V1_H
#define SDOS_XHCI_VENDOR_DEVICE_V1_H
/* Single-device transport kept for BOOT2-linked builds (size-limited).
   Native runtime class transport. Never borrow the boot disk's slot, EP0,
   transfer rings or DMA payload. Small BOOT2 builds deliberately omit it. */
#if defined(SDOS_BOOT_NO_HID) || defined(SDOS_BOOT_HID_SMALL)
static inline int vendor_port_owned(u32 port) {(void)port;return 0;}
const struct UsbDeviceHost* usb_device_host(void) {return 0;}
#else
#define VENDOR_TRBS 16U
#ifdef SDOS_BOOT_USB_RETAINED
/* BOOT2 retains this transport on i686. Fit below its stack without changing
   the boot disk/HID limits: RTS5129 uses bulk EP1/EP2 and <=1024-byte packets. */
#define VENDOR_DMA_BYTES 1024U
#define VENDOR_MAX_DCI 15U
#else
#define VENDOR_DMA_BYTES 4096U
#define VENDOR_MAX_DCI 31U
#endif
struct XhciVendorDevice {
    struct XhciTrb ep0_trbs[VENDOR_TRBS] __attribute__((aligned(256)));
    struct XhciTrb in_trbs[VENDOR_TRBS] __attribute__((aligned(256)));
    struct XhciTrb out_trbs[VENDOR_TRBS] __attribute__((aligned(256)));
    struct XhciRing ep0, in, out;
    struct UsbDeviceInfo info;
    u32 slot, mps, in_mps, out_mps;
    int ready, broken;
};
static struct XhciVendorDevice g_vendor;
static u8 g_vendor_context[(VENDOR_MAX_DCI+1)*64] __attribute__((aligned(64)));
static u8 g_vendor_input[(VENDOR_MAX_DCI+2)*64] __attribute__((aligned(64)));
static u8 g_vendor_dma[VENDOR_DMA_BYTES] __attribute__((aligned(VENDOR_DMA_BYTES)));
static int g_vendor_inside, g_vendor_quarantined;

static int vendor_port_owned(u32 port) {
    return g_vendor.slot && g_vendor.info.location==port;
}
static int vendor_command(u32 type,u32 dci,u32 address) {
    struct XhciTrb command={address,0,0,
        (type<<TRB_TYPE_SHIFT)|(g_vendor.slot<<24)|(dci<<16)};
    return submit_command(&command,0);
}
static int vendor_present(u32 handle) {
    if(handle!=1 || !g_vendor.ready || g_vendor.broken || !g_controller_ready)return 0;
    u32 status=mmio_read32(g_operational,0x400+(g_vendor.info.location-1)*16);
    /* A reconnect is a different USB address lifetime, even on the same port. */
    if((status&(XHCI_PORT_CCS|XHCI_PORT_PED))!=(XHCI_PORT_CCS|XHCI_PORT_PED) ||
       (status&(1U<<17))) {g_vendor.broken=1;return 0;}
    return 1;
}
static void vendor_retire(void) {
    g_vendor.ready=0;
    if(g_vendor.slot) {
        if(!vendor_command(10,0,0)) {
            /* A timed-out Disable Slot may still own every buffer below. */
            g_vendor_quarantined=1;g_vendor.broken=1;return;
        }
        g_dcbaa[g_vendor.slot]=0;
    }
    memory_set(&g_vendor,0,sizeof(g_vendor));
}
static int vendor_control_inner(u8 type,u8 request,u16 value,u16 index,void* data,u16 bytes) {
    if(g_vendor.broken || g_vendor_quarantined || !g_vendor.slot ||
       bytes>VENDOR_DMA_BYTES || (bytes&&!data))return -1;
    if(bytes&&!(type&0x80))memory_copy(g_vendor_dma,data,bytes);
    struct UsbSetup setup={type,request,value,index,bytes};
    if(!xhci_control_on(g_vendor.slot,&g_vendor.ep0,&setup,g_vendor_dma,bytes)) {
        g_vendor.broken=1;return -1;
    }
    if(g_control_actual>bytes){g_vendor.broken=1;return -1;}
    if(bytes&&(type&0x80))memory_copy(data,g_vendor_dma,g_control_actual);
    return (int)g_control_actual;
}
static int vendor_endpoints(const u8* b,u32 size) {
    u32 cursor=0,expected=0,seen=0;int selected=0,active=0;
    g_vendor.info.bulk_in=g_vendor.info.bulk_out=0;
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
            if(!selected && d[3]==0 && d[5]==255) {
                selected=active=1;expected=d[4];seen=0;
                g_vendor.info.interface_number=d[2];
            }
        } else if(type==5) {
            if(n<7)return 0;
            if(!active){cursor+=n;continue;}
            if(++seen>expected)return 0;
            if((d[3]&3)==2) {
                u32 mps=d[4]|((u32)d[5]<<8);
                if(!(d[2]&15) || (d[2]&0x70) || (d[2]&15)*2+((d[2]&128)?1:0)>VENDOR_MAX_DCI ||
                   (g_vendor.info.speed==3 ? mps!=512 :
                    (g_vendor.info.speed!=1 || (mps!=8 && mps!=16 && mps!=32 && mps!=64))))return 0;
                if(d[2]&128) {
                    if(g_vendor.info.bulk_in)return 0;
                    g_vendor.info.bulk_in=d[2];g_vendor.in_mps=mps;
                } else {
                    if(g_vendor.info.bulk_out)return 0;
                    g_vendor.info.bulk_out=d[2];g_vendor.out_mps=mps;
                }
            }
        }
        cursor+=n;
    }
    return cursor==size && (!active || seen==expected) && selected &&
        g_vendor.info.bulk_in && g_vendor.info.bulk_out;
}
static int vendor_enumerate(u32 port,u32 speed,u16 vendor,u16 product) {
    struct XhciTrb command={0,0,0,TRB_TYPE_ENABLE_SLOT<<TRB_TYPE_SHIFT};
    u8 descriptor[18],config[512];
    memory_set(&g_vendor,0,sizeof(g_vendor));
    g_vendor.info.location=port;g_vendor.info.speed=speed;
    g_vendor.mps=speed==3?64:8;
    ring_init(&g_vendor.ep0,g_vendor.ep0_trbs,VENDOR_TRBS);
    if(!submit_command(&command,&g_vendor.slot)) {
        g_vendor_quarantined=1;return 0;
    }
    if(!g_vendor.slot || g_vendor.slot>XHCI_MAX_SLOTS) {
        g_vendor.slot=0;g_vendor_quarantined=1;return 0;
    }
    memory_set(g_vendor_context,0,sizeof(g_vendor_context));
    memory_set(g_vendor_input,0,sizeof(g_vendor_input));
    g_dcbaa[g_vendor.slot]=phys32(g_vendor_context);
    u32* control=(u32*)g_vendor_input;
    u32* slot=(u32*)(g_vendor_input+g_context_size);
    u32* ep0=(u32*)(g_vendor_input+2*g_context_size);
    control[1]=3;
    slot[0]=(speed<<20)|(1U<<27);slot[1]=port<<16;
    ep0[1]=(g_vendor.mps<<16)|(4U<<3)|(3U<<1);
    ep0[2]=phys32(g_vendor.ep0_trbs)|1;ep0[4]=8;
    if(!vendor_command(11,0,phys32(g_vendor_input)))return 0;
    delay_ms(10);
    if(vendor_control_inner(0x80,6,0x100,0,descriptor,8)!=8 || descriptor[1]!=1)return 0;
    u32 mps=descriptor[7];
    if((mps!=8 && mps!=16 && mps!=32 && mps!=64) || (speed==3 && mps!=64))return 0;
    if(mps!=g_vendor.mps) {
        memory_set(g_vendor_input,0,sizeof(g_vendor_input));control[1]=2;
        memory_copy(ep0,g_vendor_context+g_context_size,g_context_size);
        ep0[1]=(ep0[1]&0xffff)|(mps<<16);
        if(!vendor_command(13,0,phys32(g_vendor_input)))return 0;
        g_vendor.mps=mps;
    }
    if(vendor_control_inner(0x80,6,0x100,0,descriptor,18)!=18 || descriptor[0]!=18 ||
       descriptor[1]!=1 || (descriptor[8]|((u16)descriptor[9]<<8))!=vendor ||
       (descriptor[10]|((u16)descriptor[11]<<8))!=product)return 0;
    if(vendor_control_inner(0x80,6,0x200,0,config,9)!=9)return 0;
    u32 total=config[2]|((u32)config[3]<<8);
    if(total<9 || total>sizeof(config) ||
       vendor_control_inner(0x80,6,0x200,0,config,(u16)total)!=(int)total ||
       !vendor_endpoints(config,total))return 0;
    if(vendor_control_inner(0,9,config[5],0,0,0)!=0)return 0;
    ring_init(&g_vendor.in,g_vendor.in_trbs,VENDOR_TRBS);
    ring_init(&g_vendor.out,g_vendor.out_trbs,VENDOR_TRBS);
    u32 in=(g_vendor.info.bulk_in&15)*2+1,out=(g_vendor.info.bulk_out&15)*2;
    memory_set(g_vendor_input,0,sizeof(g_vendor_input));
    control[1]=1|(1U<<in)|(1U<<out);
    memory_copy(slot,g_vendor_context,g_context_size);
    slot[0]=(slot[0]&~(31U<<27))|((in>out?in:out)<<27);
    u32* input=(u32*)(g_vendor_input+(in+1)*g_context_size);
    u32* output=(u32*)(g_vendor_input+(out+1)*g_context_size);
    input[1]=(g_vendor.in_mps<<16)|(6U<<3)|(3U<<1);
    input[2]=phys32(g_vendor.in_trbs)|1;input[4]=g_vendor.in_mps;
    output[1]=(g_vendor.out_mps<<16)|(2U<<3)|(3U<<1);
    output[2]=phys32(g_vendor.out_trbs)|1;output[4]=g_vendor.out_mps;
    if(!vendor_command(12,0,phys32(g_vendor_input)))return 0;
    g_vendor.info.handle=1;g_vendor.info.vendor=vendor;g_vendor.info.product=product;
    g_vendor.ready=1;return 1;
}
static int vendor_open(u16 vendor,u16 product,u32 index,struct UsbDeviceInfo* out) {
    if(!out || index || !vendor || !product)return 0;
    if(!g_controller_ready || g_sync_active || xhci_hid_busy() || g_vendor_inside ||
       g_vendor_quarantined)return -1;
    if(g_vendor.ready) {
        if(g_vendor.info.vendor!=vendor || g_vendor.info.product!=product || !vendor_present(1))return 0;
        *out=g_vendor.info;return 1;
    }
    g_vendor_inside=1;g_sync_active++;
    const char* old_error=g_error_stage;
    for(u32 port=1;port<=g_max_ports;port++) {
        if(storage_port_reserved(port)||(g_status==USB_HOST_STATUS_MASS_STORAGE && port==g_port_id) || xhci_hid_owns_port(port))continue;
        if(!(mmio_read32(g_operational,0x400+(port-1)*16)&XHCI_PORT_CCS))continue;
        u32 old_port=g_port_id,old_speed=g_device_speed,old_attempt=g_enumeration_attempt;
        g_enumeration_attempt=0;
        int reset=xhci_reset_port(port,0);u32 speed=g_device_speed;
        g_port_id=old_port;g_device_speed=old_speed;g_enumeration_attempt=old_attempt;
        if(!reset || speed==2 || speed>3 || !speed)continue;
        if(vendor_enumerate(port,speed,vendor,product))break;
        vendor_retire();if(g_vendor_quarantined)break;
    }
    g_error_stage=old_error;g_sync_active--;g_vendor_inside=0;
    if(!g_vendor.ready)return g_vendor_quarantined?-1:0;
    *out=g_vendor.info;return 1;
}
static int vendor_control(u32 handle,u8 type,u8 request,u16 value,u16 index,void* data,u16 bytes) {
    if(g_sync_active || xhci_hid_busy() || g_vendor_inside || !vendor_present(handle))return -1;
    g_vendor_inside=1;g_sync_active++;
    int result=vendor_control_inner(type,request,value,index,data,bytes);
    g_sync_active--;g_vendor_inside=0;return result;
}
static int vendor_bulk(u32 handle,u8 endpoint,void* data,u32 bytes) {
    if(!data || !bytes || bytes>VENDOR_DMA_BYTES || g_sync_active || xhci_hid_busy() ||
       g_vendor_inside || !vendor_present(handle) ||
       (endpoint!=g_vendor.info.bulk_in && endpoint!=g_vendor.info.bulk_out))return -1;
    g_vendor_inside=1;g_sync_active++;
    int in=(endpoint&128)!=0;
    struct XhciRing* ring=in?&g_vendor.in:&g_vendor.out;
    if(!in)memory_copy(g_vendor_dma,data,bytes);
    struct XhciTrb trb={phys32(g_vendor_dma),0,bytes,
        (TRB_TYPE_NORMAL<<TRB_TYPE_SHIFT)|TRB_IOC|(in?TRB_ISP:0)};
    u32 address=ring_push(ring,&trb),actual=0,dci=(endpoint&15)*2+(in?1:0);
    ring_doorbell(g_vendor.slot,dci);
    int ok=wait_transfer(g_vendor.slot,dci,bytes,address,0,address,&actual);
    if(!ok || actual>bytes){g_vendor.broken=1;ok=0;}
    if(ok&&in)memory_copy(data,g_vendor_dma,actual);
    g_sync_active--;g_vendor_inside=0;
    return ok?(int)actual:-1;
}
const struct UsbDeviceHost* usb_device_host(void) {
    static const struct UsbDeviceHost host={USB_DEVICE_HOST_VERSION,sizeof(struct UsbDeviceHost),
        vendor_open,vendor_control,vendor_bulk,vendor_present,delay_ms};
    return &host;
}
#endif
#endif
