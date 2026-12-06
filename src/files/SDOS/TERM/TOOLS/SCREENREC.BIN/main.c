#include "capture.h"
#include "gif.h"
#include "options.h"
#include "fs_metadata.h"
#include "storage_api.h"

static void help(const struct KernelApi* api) {
    api->print("SCREENREC -o /path/clip.gif [options]\n"
        "  --seconds 1..120   duration (default 10)\n"
        "  --fps 1..30        maximum sample rate (default 10)\n"
        "  --delay 0..30      wait before capture (default 0)\n"
        "  --width 16..1280   fit width, preserve aspect (default 640)\n"
        "  --scale 1..16      integer downscale instead of width\n"
        "  --max-mib 1..1024  output budget (default 128 MiB)\n"
        "  --overwrite       explicitly allow replacing the output\n"
        "  --foreground      do not launch a background process\n"
        "Absolute .gif path required; quote paths containing spaces.\n"
        "Example: SCREENREC -o /radeon.gif --delay 5 --seconds 15 --fps 10\n"
        "Then: GPU OPENGL 2D RADEON (repeat with SOFTWARE and a new file).\n"
        "GIF89a, no audio. Records composed desktop/cursor, not physical scanout.\n"
        "Requires DESK_CAPTURE kernel support. Extended monitors share one canvas.\n"
        "Output is limited to 1280x1024; increase downscale for larger desktops.\n"
        "Recording adds CPU/disk load. Stops automatically; never consumes keys.\n");
}
static void decimal(const struct KernelApi* api,unsigned n) {
    char b[11];unsigned i=10;b[i]=0;do {b[--i]=(char)('0'+n%10U);n/=10U;}while(n);
    api->print(b+i);
}
static void io_error(const struct KernelApi* api,int rc) {
    if(rc==STORAGE_MEDIA_READ_ONLY)api->print("This media is read only.\n");
    else if(rc==STORAGE_NO_SPACE)api->print("SCREENREC: no space left (ENOSPC).\n");
    else if(rc==STORAGE_DENIED)api->print("SCREENREC: read-only destination or permission denied.\n");
    else if(rc==STORAGE_EXISTS)api->print("SCREENREC: destination exists; use --overwrite only if intended.\n");
    else if(rc==STORAGE_UNSUPPORTED)api->print("SCREENREC: exclusive creation unsupported; output not overwritten.\n");
    else api->print("SCREENREC: file I/O failed; check mount, read-only status and permissions.\n");
}
struct Sink {const struct KernelApi* api;const char* path;};
static int append(void* context,const unsigned char* data,unsigned length) {
    struct Sink* s=context;return s->api->fs_append_file(s->path,data,length);
}
static int create(const struct KernelApi* api,const struct RecOptions* o) {
    if(o->overwrite)return api->fs_write_file(o->path,"",0);
    if(!api->storage_control)return STORAGE_UNSUPPORTED;
    struct FsCreateRequest r={0};r.size=sizeof(r);
    unsigned i=0;do {r.path[i]=o->path[i];}while(o->path[i++]);
    return api->storage_control(STORAGE_FS_CREATE,&r,sizeof(r));
}
static void pause_until(const struct KernelApi* api,unsigned start,unsigned ms) {
    while(api->uptime_ms()-start<ms)api->yield();
}
static int capture(const struct KernelApi* api,struct ScreenCapture* c) {
    return api->desktop_control(DESK_CAPTURE,c,sizeof(*c));
}
static void record(const struct KernelApi* api,const struct RecOptions* o) {
    struct ScreenCapture frames[2]={{0},{0}};
    struct GifWriter* writer=0;unsigned char* pixels=0;
    unsigned w,h,count=0,remainder=0,previous=0,budget=o->max_mib*1024U*1024U;
    int rc=0,stopped=0;
    if(!api->desktop_control||!api->uptime_ms||!api->yield||!api->mem_alloc||
       !api->mem_free||!api->fs_append_file||!api->fs_write_file) {
        api->print("SCREENREC: required capture, clock or streaming APIs are unavailable.\n");return;
    }
    if(o->delay)pause_until(api,api->uptime_ms(),o->delay*1000U);
    frames[0].size=sizeof(frames[0]);frames[0].version=SCREEN_CAPTURE_VERSION;
    if(capture(api,&frames[0])) {
        api->print("SCREENREC: DESK_CAPTURE unavailable or no graphics desktop. No file created.\n");return;
    }
    unsigned sw=frames[0].source_width,sh=frames[0].source_height;
    if(rec_dimensions(sw,sh,o,&w,&h)) {
        api->print("SCREENREC: unsupported dimensions; increase --scale or reduce --width.\n");return;
    }
    unsigned frame_bytes=gif_frame_bytes(w*h);
    if(frame_bytes+14U>budget){api->print("SCREENREC: budget cannot hold one frame.\n");return;}
    pixels=api->mem_alloc(w*h*2U);writer=api->mem_alloc(sizeof(*writer));
    if(!pixels||!writer){api->print("SCREENREC: not enough memory for two downscaled frames.\n");goto cleanup;}
    frames[0].width=w;frames[0].height=h;frames[0].stride=w;frames[0].capacity=w*h;
    frames[0].pixels=pixels;frames[1]=frames[0];frames[1].pixels=pixels+w*h;
    if(capture(api,&frames[0])||frames[0].source_width!=sw||frames[0].source_height!=sh) {
        api->print("SCREENREC: source changed before recording. No file created.\n");goto cleanup;
    }
    rc=create(api,o);if(rc){io_error(api,rc);goto cleanup;}
    struct Sink sink={api,o->path};
    rc=gif_begin(writer,append,&sink,w,h);if(rc)goto finish;
    unsigned start=frames[0].timestamp_ms,duration=o->seconds*1000U;
    unsigned period=(1000U+o->fps-1U)/o->fps;
    for(;;) {
        unsigned elapsed=api->uptime_ms()-start;
        unsigned last=frames[previous].timestamp_ms-start;
        if(writer->bytes+frame_bytes+1U>budget){stopped=1;break;}
        if(elapsed>=duration) {
            unsigned delta=last<duration?duration-last:10U;
            rc=gif_frame(writer,frames[previous].pixels,frames[previous].palette,rec_delay(delta,&remainder));
            if(!rc)count++;
            break;
        }
        if(elapsed-last<period){api->yield();continue;}
        unsigned next=previous^1U;
        if(capture(api,&frames[next])||frames[next].source_width!=sw||frames[next].source_height!=sh) {
            api->print("SCREENREC: capture stopped (source unavailable or resolution changed).\n");
            rc=gif_frame(writer,frames[previous].pixels,frames[previous].palette,rec_delay(elapsed-last,&remainder));
            if(!rc)count++;
            stopped=2;break;
        }
        unsigned stamp=frames[next].timestamp_ms-start;
        if(stamp>=duration)stamp=duration;
        /* Encode the previous snapshot with its measured on-screen interval.
           Missed deadlines are not chased with duplicate capture bursts. */
        rc=gif_frame(writer,frames[previous].pixels,frames[previous].palette,rec_delay(stamp-last,&remainder));
        if(rc)break;
        count++;previous=next;
        if(stamp==duration)break;
    }
    if(!rc)rc=gif_end(writer);
finish:
    if(rc){io_error(api,rc);api->print("SCREENREC: partial GIF retained; last frame may be incomplete.\n");}
    else {
        api->print(stopped==1?"SCREENREC: size budget reached; saved ":stopped==2?"SCREENREC: stopped early; saved ":"SCREENREC: saved ");
        api->print(o->path);api->print(" (frames=");decimal(api,count);
        api->print(", bytes=");decimal(api,writer->bytes);api->print(").\n");
    }
cleanup:
    if(writer)api->mem_free(writer);
    if(pixels)api->mem_free(pixels);
}
void app_main(const struct KernelApi* api) {
    struct RecOptions o;const char* args=api->get_command_line();
    int rc=rec_options(args?args:"",&o);
    if(rc){if(rc<0)api->print("SCREENREC: invalid arguments.\n");help(api);return;}
    if(!o.foreground) {
        char command[PROC_ARGS_MAX];unsigned n=0;
        while(args[n]){if(n+15U>=sizeof(command)){api->print("SCREENREC: command line too long.\n");return;}command[n]=args[n];n++;}
        const char* suffix=" --foreground";while(*suffix)command[n++]=*suffix++;command[n]=0;
        if(!api->proc_spawn){api->print("SCREENREC: background launch unavailable; use --foreground.\n");return;}
        int pid=api->proc_spawn("/SDOS/TERM/TOOLS/SCREENREC.BIN",command,1);
        if(pid<0){api->print("SCREENREC: background launch failed.\n");return;}
        api->print("SCREENREC: background PID ");decimal(api,(unsigned)pid);
        api->print("; auto-stop enabled. Launch GPU OPENGL now.\n");return;
    }
    record(api,&o);
}
