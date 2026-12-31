#include "record.h"
#include "h264enc.h"
#include "aacenc.h"
#include "mp4.h"
#include "desktop_api.h"
#include "screen_capture.h"
#include "sound_capture.h"
#include "fs_metadata.h"
#include "storage_api.h"

#define FILE_LIMIT 4000000000ULL        /* FAT32 has files up to 4 GiB */
#define RESERVE (3U<<20)
#define WRITE_STEP (64U<<10)               /* keys and other programs wait while the disk writes: small steps */
struct Recorder {
    const struct KernelApi* api;struct RecordOptions o;struct RecordInfo info;
    struct EncMemory memory;struct H264Enc* video;struct AacEnc* sound;struct Mp4* file;
    u32 *screen,*picture;u32 source_w,source_h,shot_w,shot_h,shot_room;
    u32 start,frames,last_key,last_shot,last_lazy,updates;      /* of this file */
    u32 before;                         /* seconds in the files before this one */
    unsigned long long before_bytes;
    short samples[AAC_FRAME*2];u32 waiting,sound_total;u8 packet[AAC_MAX_BYTES];
    int qp;u32 second,second_bytes,last_reserve,reserve_pause;
    char reserve[524];u32 reserved;     /* a file that keeps space free for the end of the recording */
    int error;const char* why;
};
static const u8 base_qp[3]={33,27,21};
static const u32 most_bytes[3]={750000,2000000,4000000};        /* a second; slow USB sticks take no more */

static u32 now(struct Recorder* r){return r->api->uptime_ms();}
static int fail(struct Recorder* r,const char* why){if(!r->why)r->why=why;r->error=1;return -1;}
static const char* reason(int rc) {
    return rc==STORAGE_NO_SPACE?"No space is left on this disk.":rc==STORAGE_MEDIA_READ_ONLY?"This disk is read only.":
        rc==STORAGE_DENIED?"No permission to write there.":rc==STORAGE_EXISTS?"This file exists already.":"The file could not be written.";
}
static void drop_reserve(struct Recorder* r){if(r->reserved){r->api->fs_delete_file(r->reserve);r->reserved=0;}}
static int append(void* context,const void* data,usize size) {
    struct Recorder* r=context;const u8* p=data;
    while(size) {
        usize n=size>WRITE_STEP?WRITE_STEP:size;int rc=r->api->fs_append_file(r->info.path,p,n);
        if(rc&&r->reserved) {           /* full: the reserve makes room for the rest, and that is the end */
            drop_reserve(r);r->info.full=1;continue;
        }
        if(rc)return fail(r,reason(rc));
        p+=n;size-=n;if(size)r->api->yield();
    }
    return 0;
}
/* The end of the file needs a list that grows with time. One small step, so that slow disks do not hold up
   the recording; what is in there does not matter: the last picture. */
static int keep_free(struct Recorder* r) {
    u32 n=r->shot_room<WRITE_STEP?r->shot_room:WRITE_STEP;
    int rc=r->api->fs_append_file(r->reserve,r->screen,n);if(!rc)r->reserved+=n;
    return rc;
}
static u32 needed(u32 ms){u32 list=ms/1000U*640U;return list>RESERVE?list+RESERVE:RESERVE;}
static void put_text(char* out,u32* n,u32 room,const char* text){while(*text&&*n+1<room)out[(*n)++]=*text++;out[*n]=0;}
static void put_number(char* out,u32* n,u32 room,u32 v){char t[11];u32 i=10;t[i]=0;do{t[--i]=(char)('0'+v%10U);v/=10U;}while(v);put_text(out,n,room,t+i);}
static void name_file(struct Recorder* r) {
    u32 n=0,length=0;while(r->o.path[length])length++;
    char stem[512];for(u32 i=0;i<length-4;i++)stem[i]=r->o.path[i];
    stem[length-4]=0;
    put_text(r->info.path,&n,sizeof(r->info.path),stem);
    if(r->info.files){put_text(r->info.path,&n,sizeof(r->info.path),"-");put_number(r->info.path,&n,sizeof(r->info.path),r->info.files+1);}
    put_text(r->info.path,&n,sizeof(r->info.path),r->o.path+length-4);
}
static int create(struct Recorder* r) {
    if(r->o.overwrite)return r->api->fs_write_file(r->info.path,"",0);
    struct FsCreateRequest q={0};q.size=sizeof(q);u32 i=0;
    do{if(i>=sizeof(q.path))return -1;q.path[i]=r->info.path[i];}while(r->info.path[i++]);
    int rc=r->api->storage_control?r->api->storage_control(STORAGE_FS_CREATE,&q,sizeof(q)):STORAGE_UNSUPPORTED;
    if(rc!=STORAGE_UNSUPPORTED)return rc;
    return r->api->fs_is_file(r->info.path)?STORAGE_EXISTS:r->api->fs_write_file(r->info.path,"",0);
}
static int shoot(struct Recorder* r,int look) {
    struct ScreenCapture c={0};c.size=sizeof(c);c.version=SCREEN_CAPTURE_TRUE_COLOR;
    if(!look){c.width=r->shot_w;c.height=r->shot_h;c.stride=r->shot_w*4U;c.capacity=r->shot_w*r->shot_h*4U;c.pixels=(u8*)r->screen;}
    int rc=r->api->desktop_control(DESK_CAPTURE,&c,sizeof(c));
    if(rc&&!look){                      /* a picture larger than the screen is refused: is it smaller now? */
        c.width=c.height=c.stride=c.capacity=0;c.pixels=0;
        if(r->api->desktop_control(DESK_CAPTURE,&c,sizeof(c))||(c.source_width==r->source_w&&c.source_height==r->source_h))return rc;
        return 1;
    }
    if(rc)return rc;
    if(look||(c.source_width==r->source_w&&c.source_height==r->source_h)){r->source_w=c.source_width;r->source_h=c.source_height;return 0;}
    return 1;                           /* another resolution now */
}
static void halve(struct Recorder* r) {
    u32 w=r->info.width,h=r->info.height;
    for(u32 y=0;y<h;y++) {
        const u32* a=r->screen+(usize)2*y*r->shot_w;const u32* b=a+r->shot_w;u32* out=r->picture+(usize)y*w;
        for(u32 x=0;x<w;x++,a+=2,b+=2) {
            u32 even=(a[0]&0xff00ffU)+(a[1]&0xff00ffU)+(b[0]&0xff00ffU)+(b[1]&0xff00ffU)+0x20002U;
            u32 odd=(a[0]&0xff00U)+(a[1]&0xff00U)+(b[0]&0xff00U)+(b[1]&0xff00U)+0x200U;
            out[x]=(even>>2&0xff00ffU)|(odd>>2&0xff00U);
        }
    }
}
static u32 updates(struct Recorder* r) {
    u32 counters[10];
    return r->api->desktop_control(DESK_COUNTERS,counters,sizeof(counters))?~r->updates:counters[3];
}
static int sound_control(struct Recorder* r,u32 operation,short* samples,u32* frames) {
    struct SoundCapture c={sizeof(c),SOUND_CAPTURE_VERSION,operation,frames?*frames:0,samples,0};
    int rc=r->api->desktop_control(DESK_SOUND,&c,sizeof(c));
    if(frames)*frames=rc?0:c.frames;
    return rc;
}
static void free_parts(struct Recorder* r) {
    if(r->file)mp4_close(r->file);
    if(r->video)h264enc_close(r->video);
    if(r->sound)aacenc_close(r->sound);
    if(r->screen)r->api->mem_free(r->screen);
    if(r->picture)r->api->mem_free(r->picture);
    r->file=0;r->video=0;r->sound=0;r->screen=r->picture=0;r->shot_room=0;
}
static int begin_file(struct Recorder* r) {
    int rc=shoot(r,1);
    if(rc)return fail(r,"The screen cannot be recorded: no desktop, or this program may not see the screen.");
    u32 w=r->source_w,h=r->source_h;
    while(w>SCREEN_CAPTURE_TRUE_MAX_WIDTH||h>SCREEN_CAPTURE_TRUE_MAX_HEIGHT){w=w*3/4;h=h*3/4;}
    if(r->o.half){r->shot_w=w&~3U;r->shot_h=h&~3U;r->info.width=r->shot_w/2;r->info.height=r->shot_h/2;}
    else{r->info.width=r->shot_w=w&~1U;r->info.height=r->shot_h=h&~1U;}
    if(r->info.width<16||r->info.height<16)return fail(r,"The screen is too small.");
    r->shot_room=r->shot_w*r->shot_h*4U;r->screen=r->api->mem_alloc(r->shot_room);
    if(r->o.half)r->picture=r->api->mem_alloc((usize)r->info.width*r->info.height*4U);
    r->video=h264enc_open(&r->memory,(int)r->info.width,(int)r->info.height,(int)r->o.fps);
    if(r->o.sound)r->sound=aacenc_open(&r->memory);
    if(!r->screen||!r->video||(r->o.half&&!r->picture)||(r->o.sound&&!r->sound)){free_parts(r);return fail(r,"Not enough memory.");}
    for(u32 i=0;i<r->shot_w*r->shot_h;i++)r->screen[i]=0;
    name_file(r);rc=create(r);
    if(rc){free_parts(r);return fail(r,rc==-1&&!r->o.overwrite?"The file could not be created. Does the folder exist?":reason(rc));}
    r->info.files++;
    u32 n=0;put_text(r->reserve,&n,sizeof(r->reserve),r->info.path);put_text(r->reserve,&n,sizeof(r->reserve),".tmp");
    if(r->api->fs_lazy_writes)r->api->fs_lazy_writes(1);
    r->reserved=0;r->api->fs_write_file(r->reserve,"",0);r->reserved=1;
    rc=keep_free(r);
    if(rc){drop_reserve(r);r->api->fs_delete_file(r->info.path);free_parts(r);return fail(r,reason(rc));}
    struct Mp4Options m={(int)r->info.width,(int)r->info.height,(int)r->o.fps,0,0,0,0,r->o.sound,append,r};
    m.sps_size=h264enc_sps(r->video,&m.sps);m.pps_size=h264enc_pps(r->video,&m.pps);
    r->file=mp4_open(&r->memory,&m);
    if(!r->file){drop_reserve(r);r->api->fs_delete_file(r->info.path);free_parts(r);return fail(r,"Not enough memory.");}
    r->info.sound=r->o.sound&&!sound_control(r,SOUND_CAPTURE_START,0,0);
    r->start=now(r);r->frames=r->last_key=r->last_shot=r->waiting=r->sound_total=r->second=r->second_bytes=0;
    r->updates=~updates(r);r->qp=base_qp[r->o.quality];r->last_lazy=r->start-1000U;r->last_reserve=r->start;r->reserve_pause=100;
    return 0;
}
static u32 frames_in(u32 ms,u32 fps){return ms/1000U*fps+ms%1000U*fps/1000U;}
static u32 frames_limit(const struct Recorder* r){return !r->o.seconds?~0U:r->before<r->o.seconds?(r->o.seconds-r->before)*r->o.fps:0;}
/* late: only so that the time is right. */
static int picture(struct Recorder* r,const u32* pixels,int key,int late) {
    const u8* data;int was_key=0,n=late?h264enc_same(r->video,&data):h264enc_frame(r->video,pixels,(int)r->info.width,key,r->qp,&data,&was_key);
    if(n<0||mp4_picture(r->file,data,(u32)n,was_key))return fail(r,"Not enough memory.");
    if(was_key)r->last_key=r->frames;
    r->frames++;r->second_bytes+=(u32)n;
    if(r->frames/r->o.fps!=r->second) {     /* too much for the disk: coarser, and finer again when it calms down */
        r->second=r->frames/r->o.fps;
        if(r->second_bytes>most_bytes[r->o.quality])r->qp=r->qp+3<44?r->qp+3:44;
        else if(r->second_bytes<most_bytes[r->o.quality]/2&&r->qp>base_qp[r->o.quality])r->qp--;
        r->second_bytes=0;
    }
    return 0;
}
/* Sound up to now. last: also what does not fill a frame, up to sample end. */
static int listen(struct Recorder* r,int last,u32 end) {
    if(!r->info.sound)return 0;
    for(;;) {
        u32 n=AAC_FRAME-r->waiting;
        if(last&&n>end-r->sound_total)n=end-r->sound_total;
        if(n&&sound_control(r,SOUND_CAPTURE_READ,r->samples+2*r->waiting,&n)){r->info.sound=0;return 0;}
        r->waiting+=n;r->sound_total+=n;
        if(r->waiting<AAC_FRAME)return 0;
        int size=aacenc_frame(r->sound,r->samples,r->packet);r->waiting=0;
        if(mp4_sound(r->file,r->packet,(u32)size))return fail(r,"Not enough memory.");
    }
}
static int end_file(struct Recorder* r) {
    /* Sound that was heard since the last picture belongs to it. */
    u32 heard=r->sound_total/48000U*r->o.fps+r->sound_total%48000U*r->o.fps/48000U,limit=frames_limit(r);
    if(heard>limit)heard=limit;
    if(r->file)while(!r->error&&r->frames&&r->frames<heard&&!picture(r,0,0,1)){}
    int rc=r->error?-1:0;
    if(r->file&&!rc) {
        u32 ms=r->frames/r->o.fps*1000U+r->frames%r->o.fps*1000U/r->o.fps,end=r->frames/r->o.fps*48000U+r->frames%r->o.fps*48000U/r->o.fps;
        if(r->sound&&r->sound_total) {
            u32 from=now(r);
            while(r->info.sound&&r->sound_total<end&&now(r)-from<300U){if(listen(r,1,end))break;r->api->yield();}
            for(int i=0;i<2&&!r->error;i++) {       /* the last one, and one for the delay of the decoder */
                for(u32 k=r->waiting*2;k<AAC_FRAME*2;k++)r->samples[k]=0;
                r->waiting=0;int size=aacenc_frame(r->sound,r->samples,r->packet);
                if(mp4_sound(r->file,r->packet,(u32)size))fail(r,"Not enough memory.");
            }
        }
        drop_reserve(r);
        if(r->error||mp4_end(r->file,r->sound_total<end?r->sound_total:end)){fail(r,"The end of the file could not be written.");rc=-1;}
        r->before+=ms/1000U;r->before_bytes+=mp4_size(r->file);
    }
    if(r->info.sound)sound_control(r,SOUND_CAPTURE_STOP,0,0);
    drop_reserve(r);if(r->api->fs_lazy_writes)r->api->fs_lazy_writes(0);
    r->frames=0;free_parts(r);return rc;
}
int record_step(struct Recorder* r) {
    if(r->error)return -1;
    if(r->info.full)return 0;
    u32 elapsed=now(r)-r->start,due=frames_in(elapsed,r->o.fps)+1,limit=frames_limit(r);
    if(r->frames>=limit)return 0;
    if(due>limit)due=limit;
    if(listen(r,0,0))return -1;
    if(r->frames>=due)return 1;
    /* Pictures that were missed look like the one before. */
    if(r->frames)while(r->frames+1<due){if(picture(r,0,0,1))return -1;}
    u32 seen=updates(r);
    if(r->frames&&seen==r->updates&&elapsed-r->last_shot<1000U){if(picture(r,0,0,0))return -1;}
    else {
        int rc=shoot(r,0);
        if(rc==1) {                     /* the size of a video cannot change: go on in another file */
            if(end_file(r)||begin_file(r))return -1;
            return 1;
        }
        if(rc) {                        /* not now, or the desktop has ended */
            if(!r->frames)return elapsed>5000U?fail(r,"The screen cannot be recorded."):1;
            return picture(r,0,0,0)?-1:1;
        }
        r->updates=seen;r->last_shot=elapsed;
        if(r->o.half)halve(r);
        if(picture(r,r->o.half?r->picture:r->screen,!r->frames||r->frames-r->last_key>=10U*r->o.fps,0))return -1;
    }
    if(r->api->fs_lazy_writes&&now(r)-r->last_lazy>=1000U) {
        r->last_lazy=now(r);r->api->fs_lazy_writes(1);
    }
    if(!r->info.full&&r->reserved<needed(elapsed)&&now(r)-r->last_reserve>=r->reserve_pause) {
        u32 from=now(r);
        if(keep_free(r)==STORAGE_NO_SPACE)r->info.full=1;     /* it has taken the rest of the disk: enough for the end */
        r->last_reserve=now(r);u32 took=r->last_reserve-from;    /* a slow disk has more important things to write */
        r->reserve_pause=took>25U?took*4U:100U;
    }
    if(mp4_size(r->file)>FILE_LIMIT&&(end_file(r)||begin_file(r)))return -1;
    return r->info.full?0:1;
}
void record_info(const struct Recorder* r,struct RecordInfo* info) {
    *info=r->info;info->seconds=r->before+(r->file?r->frames/r->o.fps:0);
    info->bytes=r->before_bytes+(r->file?mp4_size(r->file):0);
}
static struct Recorder* active;          /* for the two functions without a context */
static void* get(usize size){return active->api->mem_alloc(size);}
static void release(void* p){active->api->mem_free(p);}
struct Recorder* record_open(const struct KernelApi* api,const struct RecordOptions* o,const char** why) {
    u32 length=0;while(length<sizeof(o->path)&&o->path[length])length++;
    if(active){*why="A recording runs already.";return 0;}
    if(length<6||length>=sizeof(o->path)||o->path[0]!='/'||o->path[length-4]!='.'||o->fps<5||o->fps>60||o->quality>2) {
        *why="The file needs a full path that ends in .mp4.";return 0;
    }
    struct Recorder* r=api->mem_alloc(sizeof(*r));if(!r){*why="Not enough memory.";return 0;}
    for(usize i=0;i<sizeof(*r);i++)((u8*)r)[i]=0;
    r->api=api;r->o=*o;r->memory=(struct EncMemory){get,release};active=r;
    if(begin_file(r)){*why=r->why;active=0;api->mem_free(r);return 0;}
    return r;
}
int record_close(struct Recorder* r,struct RecordInfo* info,const char** why) {
    int rc=end_file(r);*why=r->why?r->why:"";
    if(info)record_info(r,info);
    const struct KernelApi* api=r->api;active=0;api->mem_free(r);return rc;
}
