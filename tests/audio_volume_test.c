#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/kernel/core/audio/audio.c"
#include "../src/kernel/core/audio/sound_tap.c"
static u32 test_ms;static u32 uptime(void){return test_ms;}
const struct KernelApi* kernel_api_get_table(void){static const struct KernelApi api={.uptime_ms=uptime};return &api;}
int task_current(void){return 1;}
void* kernel_api_mem_alloc(usize n){return malloc(n);}
void kernel_api_mem_free(void* p){free(p);}
static unsigned char received[8192];static usize received_bytes;
static int capture(const void* p,usize frames){usize n=frames*g_drivers[0].channels*(g_drivers[0].bits_per_sample/8);assert(received_bytes+n<=sizeof(received));memcpy(received+received_bytes,p,n);received_bytes+=n;return (int)frames;}
static int opened;static int open_any(u32 r,u8 c,u8 b){(void)r;(void)b;opened=c;return 0;}
/* A pretend driver file: report says how many speakers it has, 0: it has no audio_channels. */
static int report;static int one(void){return 1;}static int speakers(void){return report;}static void nothing(void){}
int fat32_list_dir(const char* path,usize index,struct FsDirEntry* e){(void)path;if(index)return 0;memset(e,0,sizeof(*e));strcpy(e->name,"TEST.LIB");return 1;}
int kernel_api_lib_open(const char* path){(void)path;return 1;}
int kernel_api_lib_close(int handle){(void)handle;return 0;}
void* kernel_api_lib_get_export(int handle,const char* name){(void)handle;
    return !strcmp(name,"audio_driver_api")||!strcmp(name,"audio_probe")?(void*)one:!strcmp(name,"audio_open")?(void*)open_any:!strcmp(name,"audio_write")?(void*)capture:
        !strcmp(name,"audio_stop")?(void*)nothing:!strcmp(name,"audio_channels")&&report?(void*)speakers:0;}
static int most(int says){report=says;kernel_api_audio_refresh();for(int n=8;n>0;n-=2)if(!kernel_api_audio_open(44100,(u8)n,16)){assert(opened==n);return n;}return 0;}
static int off_file;int driver_is_disabled(const char* path){assert(!strcmp(path,"/SDOS/DRIVERS/AUDIO/TEST.LIB"));return off_file;}
static int shut;static int shutdown_(void){shut++;return 0;}
static void switching(void){
    const char* p="/SDOS/DRIVERS/AUDIO/TEST.LIB";short pcm[8]={0};struct AudioInfo info;
    off_file=0;kernel_api_audio_refresh();assert(!kernel_api_audio_open(48000,2,16));received_bytes=0;assert(kernel_api_audio_write(pcm,4)==4);
    /* off while a program plays: silence, but it is not held up; no other program gets sound */
    assert(!audio_switch_driver(p,shutdown_,1)&&shut==1);assert(kernel_api_audio_write(pcm,4)<0&&received_bytes==16&&kernel_api_audio_writable_frames()==2048);
    assert(kernel_api_audio_open(48000,2,16)==-1&&kernel_api_audio_set_active("TEST")==-2);
    /* on again: opened as the program had it */
    opened=0;assert(!audio_switch_driver(p,shutdown_,0)&&opened==2&&kernel_api_audio_write(pcm,4)==4);
    /* the program ends while it is off: not opened again */
    assert(!audio_switch_driver(p,shutdown_,1));kernel_api_audio_stop();opened=0;assert(!kernel_api_audio_writable_frames());assert(!audio_switch_driver(p,shutdown_,0)&&!opened);
    /* off since the start of the system, also after looking for drivers again */
    off_file=1;kernel_api_audio_refresh();assert(!kernel_api_audio_get_info(0,&info)&&!info.available&&!info.active&&kernel_api_audio_open(48000,2,16)==-1);
    shut=0;assert(!audio_switch_driver(p,shutdown_,1)&&!shut);off_file=0;assert(!audio_switch_driver(p,shutdown_,0)&&!kernel_api_audio_open(48000,2,16));
    opened=0;assert(!audio_reset_driver(p,shutdown_)&&shut==1&&opened==2);assert(audio_switch_driver("/X.LIB",shutdown_,1)<0);
}
int main(void){
    g_initialized=1;g_driver_count=1;g_drivers[0].active=1;g_drivers[0].available=1;g_drivers[0].write=capture;
    g_drivers[0].channels=2;g_drivers[0].bits_per_sample=16;
    short pcm[2048];for(int i=0;i<2048;i++)pcm[i]=i%2?-20000:20000;
    assert(kernel_api_audio_volume(-2)==-1&&kernel_api_audio_volume(101)==-1);
    assert(kernel_api_audio_volume(50)==50);assert(kernel_api_audio_write(pcm,1024)==1024&&received_bytes==4096);
    for(int i=0;i<2048;i++){short v;memcpy(&v,received+i*2,2);assert(v==(i%2?-10000:10000));assert(pcm[i]==(i%2?-20000:20000));}
    received_bytes=0;kernel_api_audio_volume(0);assert(kernel_api_audio_write(pcm,1024)==1024);for(int i=0;i<4096;i++)assert(!received[i]);
    unsigned char bytes[]={0,128,255};received_bytes=0;g_drivers[0].channels=1;g_drivers[0].bits_per_sample=8;
    kernel_api_audio_volume(50);assert(kernel_api_audio_write(bytes,3)==3);assert(received[0]==64&&received[1]==128&&received[2]==191);
    g_drivers[0].open=open_any;g_drivers[0].max_channels=2;assert(kernel_api_audio_open(44100,6,16)==-2&&!opened&&!kernel_api_audio_open(44100,2,16)&&opened==2);
    g_drivers[0].max_channels=6;assert(kernel_api_audio_open(44100,8,16)==-2&&!kernel_api_audio_open(44100,6,16)&&opened==6);
    received_bytes=0;assert(kernel_api_audio_write(pcm,341)==341&&received_bytes==341*12);for(int i=0;i<2046;i++){short v;memcpy(&v,received+i*2,2);assert(v==(i%2?-10000:10000));}
    assert(most(0)==2&&most(2)==2&&most(4)==4&&most(6)==6&&most(8)==8&&most(100)==8&&most(-1)==2);
    switching();
    puts("PASS PCM volume: 8/16-bit, stereo, chunked writes, mute, bounds, 5.1, reported speakers, switched off and on, caller buffers unchanged");
}
