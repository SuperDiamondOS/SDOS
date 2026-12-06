#include "virtio_mmio.h"
#define SLOTS 16U
#define PERIOD 1024U
struct PcmInfo {u32 node,features,formats[2],rates[2];u8 direction,min,max,pad[5];};
struct Parameters {u32 code,stream,buffer_bytes,period_bytes,features;u8 channels,format,rate,pad;};
struct Packet {u32 stream;u8 pcm[PERIOD*4];};
static struct VirtQueue control,events,tx,rx;
static struct Packet packets[SLOTS];
static struct {u32 code,latency;} statuses[SLOTS];
static u32 frame_counts[SLOTS],event_data[VQ_SIZE][2];
static u32 request[8],response[80];
static u32 base,stream,frame_bytes,rate,queued;
static int ready,opened,fault;
static void copy(void* to,const void* from,u32 n){u8* d=to;const u8* s=from;while(n--)*d++=*s++;}
static int command(const void* data,u32 bytes,u32 reply_bytes) {
    if(!ready||bytes>sizeof(request)||reply_bytes>sizeof(response))return -1;
    copy(request,data,bytes);for(u32 i=0;i<80;i++)response[i]=0;
    virt_desc(&control,0,request,bytes,1,1);virt_desc(&control,1,response,reply_bytes,2,0);
    virt_offer(&control,0);virt_notify(&control);u32 used;
    if(virt_wait(&control,&used)){ready=0;fault=1;return -1;}
    return used>=4&&response[0]==0x8000?0:-1;
}
static int operation(u32 code){u32 message[2]={code,stream};return command(message,8,4);}
int audio_driver_api(void){return 1;}
int audio_bind_device(u32 address){base=address;return 0;}
int audio_probe(void) {
    if(ready)return 1;
    if(virt_begin(base,25)||virt_queue(&control,base,0)||virt_queue(&events,base,1)||
       virt_queue(&tx,base,2)||virt_queue(&rx,base,3))return 0;
    for(u16 i=0;i<VQ_SIZE;i++){virt_desc(&events,i,event_data[i],8,2,0);virt_offer(&events,i);}
    control.regs[0x70/4]=15;virt_notify(&events);ready=1;
    u32 count=control.regs[0x104/4];if(count>8)count=8;
    for(u32 i=0;i<count;i++) {
        u32 query[4]={0x100,i,1,sizeof(struct PcmInfo)};
        if(command(query,sizeof(query),4+sizeof(struct PcmInfo)))continue;
        struct PcmInfo info;copy(&info,response+1,sizeof(info));
        if(!info.direction&&(info.formats[0]&(1U<<5))&&info.min<=2&&info.max>=2){stream=i;return 1;}
    }
    ready=0;return 0;
}
void audio_poll(void) {
    if(!ready)return;
    u32 id,length;int status;
    while((status=virt_pop(&tx,&id,&length))>0) {
        if((id&1)||id/2>=SLOTS||!frame_counts[id/2]){fault=1;break;}
        u32 slot=id/2;
        if(length<8||statuses[slot].code!=0x8000)fault=1;
        queued-=frame_counts[slot];frame_counts[slot]=0;
    }
    if(status<0)fault=1;
    while(virt_pop(&events,&id,&length)>0){virt_offer(&events,(u16)id);virt_notify(&events);}
}
void audio_stop(void) {
    if(!opened)return;
    (void)operation(0x105);(void)operation(0x103);
    audio_poll();opened=0;queued=0;
    for(u32 i=0;i<SLOTS;i++)frame_counts[i]=0;
}
int audio_open(u32 sample_rate,u8 channels,u8 bits) {
    static const u32 rates[]={5512,8000,11025,16000,22050,32000,44100,48000,64000,88200,96000,176400,192000,384000};
    if(!audio_probe())return -1;
    if(bits!=16||(channels!=1&&channels!=2))return -2;
    u32 r=0;while(r<14&&rates[r]!=sample_rate)r++;if(r==14)return -2;
    audio_stop();fault=0;frame_bytes=channels*2;rate=sample_rate;
    struct Parameters p={0x101,stream,SLOTS*PERIOD*frame_bytes,PERIOD*frame_bytes,0,channels,5,(u8)r,0};
    if(command(&p,sizeof(p),4)||operation(0x102)||operation(0x104))return -3;
    opened=1;return 0;
}
int audio_write(const void* pcm,usize frames) {
    if(!opened||!pcm||fault||frames>0x100000)return -1;
    const u8* input=pcm;usize done=0;u32 start=virt_ticks();
    while(done<frames) {
        audio_poll();if(fault)return -1;
        u32 slot=0;while(slot<SLOTS&&frame_counts[slot])slot++;
        if(slot==SLOTS){if((u32)(virt_ticks()-start)>virt_frequency()*2U)return -2;continue;}
        u32 count=frames-done;if(count>PERIOD)count=PERIOD;
        packets[slot].stream=stream;copy(packets[slot].pcm,input+done*frame_bytes,count*frame_bytes);
        statuses[slot].code=0;frame_counts[slot]=count;queued+=count;
        u16 head=(u16)(slot*2);
        virt_desc(&tx,head,&packets[slot],4+count*frame_bytes,1,head+1);
        virt_desc(&tx,head+1,&statuses[slot],8,2,0);
        virt_offer(&tx,head);virt_notify(&tx);done+=count;start=virt_ticks();
    }
    return (int)done;
}
usize audio_buffered_frames(void){audio_poll();return opened?queued:0;}
usize audio_writable_frames(void) {
    audio_poll();if(!opened||fault)return 0;u32 free=0;
    for(u32 i=0;i<SLOTS;i++)if(!frame_counts[i])free+=PERIOD;return free;
}
int audio_drain(void) {
    if(!opened)return -1;u32 start=virt_ticks();
    while(queued&&!fault){audio_poll();if((u32)(virt_ticks()-start)>virt_frequency()*3U)return -2;}
    return fault?-1:0;
}
