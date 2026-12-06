#include "bcm2835.h"
#include "usb_hid_host.h"
#include "../USBSTACK.LIB/hid_interface.h"

#define MAX_DEVICES 16
#define MAX_HUB_PORTS 8
#define HC(n) (0x500U+32U*(n))
#define DONE 1U
#define HALTED 2U
#define NAK 16U
#define ACK 32U
#define NYET 64U
#define ERRORS (4U|8U|128U|256U|512U|1024U)
#define ENABLE 0x80000000U
#define DISABLE 0x40000000U
struct Device {u8 used,address,speed,mps,parent,port,hub_ports,hub_power;u8 tt,tt_port;};
struct Endpoint {
    u8 used,device,number,kind,mps,pid,active;
    u8 split,dead,halt_pending,reserved;
    u32 started,due,interval_us;
    struct HidMouse mouse;
    u8 buffer[64] __attribute__((aligned(64)));
};
static struct Device devices[MAX_DEVICES];
static struct Endpoint endpoints[USB_HID_DEVICES];
static u8 control_buffer[512] __attribute__((aligned(64)));
static u32 base,root_speed,last_hub_poll,endpoint_limit;
static int initialized,inside,scan_hub,scan_port=1,next_endpoint;
/* Exported in the ELF symbol table for diagnostics, not part of the ABI. */
volatile u32 dwc2_stage,dwc2_error,dwc2_reports,dwc2_keyboards,dwc2_mice;
static u32 read_reg(u32 r){return bcm_read(base+r);}
static void write_reg(u32 r,u32 v){bcm_write(base+r,v);}
static u16 word(const u8* p){return (u16)(p[0]|p[1]<<8);}
static int expired(u32 start,u32 us){return (u32)(bcm_time()-start)>=us;}
static u32 dma(void* p){return (u32)(usize)p|0xc0000000U;}
static void zero(void* p,u32 n){u8* b=p;while(n--)*b++=0;}
static void copy(void* d,const void* s,u32 n){u8* a=d;const u8* b=s;while(n--)*a++=*b++;}
static int wait_clear(u32 reg,u32 bits,u32 timeout) {
    u32 start=bcm_time();while(read_reg(reg)&bits)if(expired(start,timeout))return -1;return 0;
}
static int channel_halt(unsigned channel) {
    u32 reg=HC(channel),v=read_reg(reg);
    if(v&ENABLE){write_reg(reg,v|ENABLE|DISABLE);if(wait_clear(reg,ENABLE,2000))return -1;}
    write_reg(reg+8,0x3fff);return 0;
}
static u32 split_route(const struct Device* d) {
    return d->tt?(ENABLE|(3U<<14)|((u32)d->tt<<7)|d->tt_port):0;
}
static void submit(unsigned channel,const struct Device* d,u8 ep,int in,int type,
                   u8 mps,u8 pid,void* buffer,u32 length,u32 split) {
    u32 reg=HC(channel);
    write_reg(reg+8,0x3fff);write_reg(reg+12,0);
    write_reg(reg+4,split);
    write_reg(reg+16,length|(1U<<19)|((u32)pid<<29));
    write_reg(reg+20,dma(buffer));
    u32 c=mps|((u32)ep<<11)|(in?1U<<15:0)|(d->speed==2?1U<<17:0)|
          ((u32)type<<18)|(1U<<20)|((u32)d->address<<22);
    if((read_reg(0x408)&1)==0)c|=1U<<29;
    bcm_barrier();write_reg(reg,c|ENABLE);
}
/* Control requests use one DMA packet at a time. IN lengths are rounded up to
   the endpoint MPS, and only the validated received bytes leave this buffer. */
static int packet(const struct Device* d,int in,u8 pid,void* data,u32 length) {
    if(length>d->mps||d->mps>64)return -1;
    if(channel_halt(0))return -1;
    u32 size=in?d->mps:length,route=split_route(d),start=bcm_time();
    if(!in)copy(control_buffer,data,length);
    for(unsigned tries=0;tries<32&&!expired(start,100000);tries++) {
        submit(0,d,0,in,0,d->mps,pid,control_buffer,size,route);
        for(;;) {
            u32 status=read_reg(HC(0)+8);
            if(status&HALTED) {
                dwc2_error=status;
                if(status&ERRORS)return -1;
                if(status&DONE) {
                    u32 residual=read_reg(HC(0)+16)&0x7ffff;
                    if(residual>size)return -1;
                    u32 got=size-residual;
                    if(in){if(got>length)return -1;copy(data,control_buffer,got);}
                    return (int)got;
                }
                if(route && (status&ACK)) {route|=1U<<16;bcm_delay(150);break;}
                if(status&NYET){bcm_delay(150);break;}
                if(status&NAK){route=split_route(d);bcm_delay(1000);break;}
                return -1;
            }
            if(expired(start,100000)) {channel_halt(0);return -1;}
        }
    }
    channel_halt(0);return -1;
}
static int control(struct Device* d,u8 type,u8 request,u16 value,u16 index,void* data,u16 size) {
    u8 setup[8]={type,request,(u8)value,(u8)(value>>8),(u8)index,(u8)(index>>8),(u8)size,(u8)(size>>8)};
    if(size>512 || (size&&!data) || packet(d,0,3,setup,8)!=8)return -1;
    int in=(type&0x80)!=0;u32 done=0;u8 pid=2;
    while(done<size) {
        u32 n=size-done;if(n>d->mps)n=d->mps;
        int got=packet(d,in,pid,(u8*)data+done,n);if(got<0)return -1;
        done+=(u32)got;pid^=2;
        if((u32)got<n)break;
    }
    if(packet(d,size?!in:1,2,0,0)!=0)return -1;
    return (int)done;
}
static int hid_control(void* device,u8 type,u8 request,u16 value,u16 index,void* data,u16 size) {
    return control(device,type,request,value,index,data,size);
}
static int port_status(struct Device* hub,u8 port,u32* status) {
    u8 data[4];if(control(hub,0xa3,0,0,port,data,4)!=4)return -1;
    *status=(u32)word(data)|((u32)word(data+2)<<16);return 0;
}
static int reset_port(struct Device* hub,u8 port,u32* status) {
    if(control(hub,0x23,3,4,port,0,0)<0)return -1;
    bcm_delay(60000);
    for(unsigned i=0;i<20;i++) {
        if(port_status(hub,port,status))return -1;
        if(!(*status&1))return -1;
        if(!(*status&16)&&(*status&2)) {
            (void)control(hub,0x23,1,20,port,0,0);
            (void)control(hub,0x23,1,16,port,0,0);bcm_delay(10000);return 0;
        }
        bcm_delay(10000);
    }
    return -1;
}
static void remove_device(unsigned id) {
    if(id>=MAX_DEVICES||!devices[id].used)return;
    for(unsigned i=1;i<MAX_DEVICES;i++)if(devices[i].used&&devices[i].parent==id)remove_device(i);
    for(unsigned i=0;i<USB_HID_DEVICES;i++)if(endpoints[i].used&&endpoints[i].device==id) {
        endpoints[i].halt_pending=channel_halt(i+1)!=0;endpoints[i].active=0;endpoints[i].dead=1;
    }
    devices[id].used=0;
}
static int enumerate(unsigned id,unsigned depth);
static void enumerate_port(unsigned hub_id,u8 port,unsigned depth) {
    struct Device* hub=&devices[hub_id];u32 status;
    if(depth>3||port_status(hub,port,&status)||!(status&1))return;
    for(unsigned i=1;i<MAX_DEVICES;i++)if(devices[i].used&&devices[i].parent==hub_id&&devices[i].port==port)return;
    unsigned id;for(id=1;id<MAX_DEVICES;id++)if(!devices[id].used)break;
    if(id==MAX_DEVICES||reset_port(hub,port,&status))return;
    struct Device* d=&devices[id];zero(d,sizeof(*d));
    d->used=1;d->speed=(status&0x400)?0:(status&0x200)?2:1;d->mps=8;
    d->parent=(u8)hub_id;d->port=port;
    if(d->speed!=0) {
        if(hub->speed==0){d->tt=hub->address;d->tt_port=port;}
        else{d->tt=hub->tt;d->tt_port=hub->tt_port;}
    }
    if(enumerate(id,depth))remove_device(id);
}
static int enumerate(unsigned id,unsigned depth) {
    struct Device* d=&devices[id];u8 desc[18],cfg[512];
    dwc2_stage=10+id;
    if(control(d,0x80,6,0x100,0,desc,8)!=8||desc[1]!=1)return -1;
    if(desc[7]!=8&&desc[7]!=16&&desc[7]!=32&&desc[7]!=64)return -1;
    d->mps=desc[7];
    unsigned address;
    for(address=1;address<=127;address++) {
        unsigned i;for(i=0;i<MAX_DEVICES;i++)if(devices[i].used&&devices[i].address==address)break;
        if(i==MAX_DEVICES)break;
    }
    if(address>127)return -1;
    if(control(d,0,5,(u16)address,0,0,0))return -1;
    bcm_delay(5000);d->address=(u8)address;
    if(control(d,0x80,6,0x100,0,desc,18)!=18)return -1;
    if(control(d,0x80,6,0x200,0,cfg,9)!=9||cfg[1]!=2||cfg[0]<9)return -1;
    unsigned total=word(cfg+2);if(total<9||total>sizeof(cfg))return -1;
    if(control(d,0x80,6,0x200,0,cfg,(u16)total)!=(int)total)return -1;
    if(control(d,0,9,cfg[5],0,0,0))return -1;
    if(desc[4]==9) {
        u8 hub[9];if(depth>=3||control(d,0xa0,6,0x2900,0,hub,9)<7)return -1;
        d->hub_ports=hub[2];if(d->hub_ports>MAX_HUB_PORTS)d->hub_ports=MAX_HUB_PORTS;
        d->hub_power=hub[5];
        for(u8 port=1;port<=d->hub_ports;port++)(void)control(d,0x23,3,8,port,0,0);
        bcm_delay((u32)d->hub_power*2000+100000);
        for(u8 port=1;port<=d->hub_ports;port++)enumerate_port(id,port,depth+1);
        return 0;
    }
    unsigned cursor=0;struct HidInterface interface;int found;
    while((found=hid_interface_next(cfg,total,&cursor,&interface))>0) {
        if((d->speed==2&&interface.mps>8)||(d->speed==0&&interface.interval>16))continue;
        unsigned slot;for(slot=0;slot<endpoint_limit;slot++)if(!endpoints[slot].used)break;
        if(slot==endpoint_limit)break;
        struct Endpoint* e=&endpoints[slot];zero(e,sizeof(*e));
        enum HidProtocol protocol=hid_interface_prepare(&interface,&e->mouse,d,hid_control);
        if(!protocol)continue;
        e->kind=protocol==HID_PROTOCOL_MOUSE?USB_HID_MOUSE_RELATIVE:
                protocol==HID_PROTOCOL_KEYBOARD?USB_HID_KEYBOARD:USB_HID_MOUSE;
        e->used=1;e->device=(u8)id;e->number=interface.endpoint;e->mps=interface.mps;
        e->interval_us=d->speed==0?125U<<(interface.interval-1):(u32)interface.interval*1000;
        e->due=bcm_time();if(e->kind==USB_HID_KEYBOARD)dwc2_keyboards++;else dwc2_mice++;
    }
    if(found<0)return -1;
    return 0;
}
static void root_attach(void) {
    if(!(read_reg(0x440)&1)){dwc2_stage=3;return;}
    write_reg(0x440,(1U<<12)|(1U<<8));bcm_delay(60000);
    write_reg(0x440,1U<<12);bcm_delay(20000);
    if(!(read_reg(0x440)&4)){dwc2_stage=4;return;}
    root_speed=(read_reg(0x440)>>17)&3;
    /* BCM2835 uses the UTMI PHY, including a 48 MHz clock for FS/LS. */
    write_reg(0x400,root_speed==0?0:1);
    write_reg(0x404,root_speed==0?60000:48000);
    devices[0]=(struct Device){.used=1,.speed=(u8)root_speed,.mps=8,.parent=255};
    if(enumerate(0,0))remove_device(0);
    dwc2_stage=100;
}
static int host_init(u32 mmio) {
    if(initialized)return 0;
    if(mmio!=0x20980000)return -1;base=mmio;dwc2_stage=1;
    volatile u32 power[8] __attribute__((aligned(16)))={32,0,0x28001,8,0,3,3,0};
    if(bcm_mailbox(power))return -1;
    if((read_reg(0x40)&0xffff0000U)!=0x4f540000)return -1;
    write_reg(0xe00,0);write_reg(8,0);write_reg(0x18,0);
    u32 start=bcm_time();while(!(read_reg(0x10)&0x80000000U))if(expired(start,100000))return -1;
    write_reg(0x10,1);if(wait_clear(0x10,1,100000))return -1;
    bcm_delay(10000);
    write_reg(0xc,(read_reg(0xc)&~((1U<<30)|(1U<<6)|(1U<<4)|(1U<<3)))|(1U<<29));
    bcm_delay(50000);
    write_reg(8,1U<<5);write_reg(0x400,0);
    unsigned channels=((read_reg(0x48)>>14)&15)+1;
    if(channels<2)return -1;
    endpoint_limit=channels-1;if(endpoint_limit>USB_HID_DEVICES)endpoint_limit=USB_HID_DEVICES;
    for(unsigned i=0;i<channels;i++){if(channel_halt(i))return -1;write_reg(HC(i)+12,0);}
    u32 fifo=read_reg(0x4c)>>16;if(fifo<1024)return -1;
    write_reg(0x24,512);write_reg(0x28,(256U<<16)|512);write_reg(0x100,((fifo-768)<<16)|768);
    write_reg(0x10,(0x10U<<6)|(1U<<5)|(1U<<4));if(wait_clear(0x10,0x30,100000))return -1;
    write_reg(0x14,0xffffffff);write_reg(0x418,0);
    dwc2_stage=2;write_reg(0x440,1U<<12);bcm_delay(100000);
    initialized=1;
    root_attach();last_hub_poll=bcm_time();return 0;
}
static void hub_poll(void) {
    if(!expired(last_hub_poll,250000))return;
    last_hub_poll=bcm_time();
    if(!(read_reg(0x440)&1)) {remove_device(0);return;}
    if(!devices[0].used){root_attach();return;}
    /* One downstream port per poll keeps normal GUI input responsive. */
    for(unsigned n=0;n<MAX_DEVICES;n++) {
        struct Device* hub=&devices[scan_hub];
        if(hub->used&&hub->hub_ports) {
            u32 status;u8 port=(u8)scan_port;
            if(!port_status(hub,port,&status)) {
                if(status&(1U<<16)) {
                    for(unsigned i=1;i<MAX_DEVICES;i++)if(devices[i].used&&devices[i].parent==scan_hub&&devices[i].port==port)remove_device(i);
                    (void)control(hub,0x23,1,16,port,0,0);
                }
                if(!(status&1)) {
                    for(unsigned i=1;i<MAX_DEVICES;i++)if(devices[i].used&&devices[i].parent==scan_hub&&devices[i].port==port)remove_device(i);
                }else enumerate_port((unsigned)scan_hub,port,1);
            }
            if(++scan_port>hub->hub_ports){scan_port=1;scan_hub=(scan_hub+1)%MAX_DEVICES;}
            return;
        }
        scan_hub=(scan_hub+1)%MAX_DEVICES;scan_port=1;
    }
}
static int host_next(struct UsbHidReport* report) {
    if(!initialized||!report||inside)return 0;inside=1;
    int result=0;u32 now=bcm_time();
    for(unsigned n=0;n<USB_HID_DEVICES;n++) {
        unsigned slot=(unsigned)(next_endpoint+n)%USB_HID_DEVICES,ch=slot+1;
        struct Endpoint* e=&endpoints[slot];if(!e->used)continue;
        if(e->dead) {
            if(e->halt_pending&&(read_reg(HC(ch))&ENABLE))continue;
            *report=(struct UsbHidReport){.id=slot,.kind=USB_HID_REMOVED};e->used=0;result=1;next_endpoint=(int)(slot+1);break;
        }
        if(e->active) {
            u32 status=read_reg(HC(ch)+8);
            if(status&HALTED) {
                e->active=0;
                if((status&DONE)&&!(status&ERRORS)) {
                    u32 residual=read_reg(HC(ch)+16)&0x7ffff;
                    if(residual<=e->mps) {
                        u32 got=e->mps-residual;
                        bcm_barrier();e->pid^=2;dwc2_reports++;
                        if(e->kind==USB_HID_MOUSE_RELATIVE) {
                            struct HidMouseSample sample;
                            if(hid_mouse_decode(&e->mouse,e->buffer,got,&sample)) {
                                *report=(struct UsbHidReport){.id=slot,.kind=e->kind,.length=9};
                                report->data[0]=sample.buttons;
                                for(unsigned i=0;i<4;i++) {
                                    report->data[1+i]=(u8)((u32)sample.dx>>(i*8));
                                    report->data[5+i]=(u8)((u32)sample.dy>>(i*8));
                                }
                                result=1;
                            }
                        } else {
                            *report=(struct UsbHidReport){.id=slot,.kind=e->kind,.length=got};
                            copy(report->data,e->buffer,got);result=1;
                        }
                    }
                    e->split=0;
                } else if(e->split&&(status&(ACK|NYET))&&!(status&ERRORS)) {
                    if(++e->reserved<8){e->split=2;e->due=now+150;}else e->split=0;
                } else {e->split=0;if(status&ERRORS)dwc2_error=status;}
                if(!e->split){e->reserved=0;e->due=now+e->interval_us;}
                if(result){next_endpoint=(int)(slot+1);break;}
            } else if((u32)(now-e->started)>10000) {
                if(channel_halt(ch)) {inside=0;return -1;}
                e->active=0;e->split=0;e->due=now+10000;
            }
        }
        if(!e->active&&(int)(now-e->due)>=0) {
            const struct Device* d=&devices[e->device];u32 route=split_route(d);
            if(route){if(e->split==2)route|=1U<<16;else e->split=1;}
            submit(ch,d,e->number,1,3,e->mps,e->pid,e->buffer,e->mps,route);
            e->active=1;e->started=now;
        }
    }
    if(!result)hub_poll();inside=0;return result;
}
const struct UsbHidHost* usb_hid_host(void) {
    static const struct UsbHidHost api={USB_HID_HOST_VERSION,sizeof(struct UsbHidHost),host_init,host_next,bcm_time};return &api;
}
