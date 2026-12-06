#include "gpu.h"
#include "timing.h"
#include "status.h"
#include "../../../GUI/CORE/GUI.BIN/gui_common.h"
#include "../../../LIBS/GRAPHICS/OPENGL.LIB/sdgl.h"
#include "../../../DRIVERS/GPU/RADEON.LIB/radeon.h"
#include "../../../PROGRAMS/SDPYTHON/BIN/PYTHON.BIN/gui_clock.h"
static unsigned milliseconds(const struct KernelApi* api,struct PyGuiClock* clock) {
    if(api->uptime_ms)return api->uptime_ms();
    unsigned second=PY_CLOCK_UNAVAILABLE;
    unsigned long long cycles=sdos_cycles();
    if(clock->phase<3 || cycles-clock->last_poll>=(unsigned long long)clock->cycles_per_ms*20U) {
        struct RtcDateTime rtc;
        if(!api->rtc_get_time(&rtc))second=((unsigned)rtc.hour*60+rtc.minute)*60+rtc.second;
    }
    return py_clock_sample(clock,cycles,second);
}
static int sine(int angle){angle%=360;if(angle<0)angle+=360;int sign=angle>180?-1:1;if(angle>180)angle-=180;int t=angle*(180-angle);return sign*(4*t*1024/(40500-t));}
static void vertex(const struct SdGlApi* gl,struct SdGlContext* c,int x,int y){gl->glVertex3x(c,x,y,0);}
static void box(const struct SdGlApi* gl,struct SdGlContext* c,int x,int y,int w,int h) {
    gl->glBegin(c,SDGL_TRIANGLES);
    vertex(gl,c,x,y);vertex(gl,c,x+w,y);vertex(gl,c,x,y+h);
    vertex(gl,c,x+w,y);vertex(gl,c,x+w,y+h);vertex(gl,c,x,y+h);gl->glEnd(c);
}
static void dvd(const struct SdGlApi* gl,struct SdGlContext* c,unsigned ms) {
    static const unsigned char letters[3][7]={{30,17,17,17,17,17,30},{17,17,17,17,17,10,4},{30,17,17,17,17,17,30}};
    unsigned phase=(ms/16)%4000;int x=(int)(phase%2000);if(x>1000)x=2000-x;
    int y=(int)((ms/19)%2000);if(y>1000)y=2000-y;
    x=-60000+x*80;y=-57000+y*95;
    unsigned hue=(ms/3000)%3;
    gl->glColor3ub(c,hue==0?255:60,hue==1?255:90,hue==2?255:90);
    for(int letter=0;letter<3;letter++)for(int row=0;row<7;row++)for(int col=0;col<5;col++)
        if(letters[letter][row]&(1<<(4-col)))box(gl,c,x+(letter*6+col)*2400,y+(6-row)*2400,2100,2100);
}
static void cube(const struct SdGlApi* gl,struct SdGlContext* c,unsigned ms) {
    static const unsigned char faces[6][4]={{0,1,3,2},{4,6,7,5},{0,4,5,1},{2,3,7,6},{0,2,6,4},{1,5,7,3}};
    static const unsigned char colors[6][3]={{255,70,45},{45,190,255},{250,210,50},{60,245,100},{200,65,245},{255,135,25}};
    int angle=(int)((ms/25)%360),s=sine(angle),co=sine(angle+90),sx=sine(angle/2),cx=sine(angle/2+90),p[8][3];
    for(int i=0;i<8;i++) {
        int x=(i&1)?800:-800,y=(i&2)?800:-800,z=(i&4)?800:-800;
        int rx=(x*co+z*s)/1024,rz=(z*co-x*s)/1024;
        int ry=(y*cx-rz*sx)/1024;rz=(y*sx+rz*cx)/1024;
        p[i][0]=rx*65536/(rz+3500)*300/480;p[i][1]=ry*65536/(rz+3500);p[i][2]=rz*20;
    }
    for(int f=0;f<6;f++) {
        gl->glColor3ub(c,colors[f][0],colors[f][1],colors[f][2]);gl->glBegin(c,SDGL_TRIANGLES);
        const int order[6]={0,1,2,0,2,3};
        for(int n=0;n<6;n++){int i=faces[f][order[n]];gl->glVertex3x(c,p[i][0],p[i][1],p[i][2]);}gl->glEnd(c);
    }
}
int gpu_demo(const struct KernelApi* api,int three_d,int hardware) {
    int handle=api->lib_open("/SDOS/LIBS/GRAPHICS/OPENGL.LIB");if(handle<=0)return -1;
    const struct SdGlApi* (*get)(void)=api->lib_get_export(handle,"sdgl_api");
    const struct SdGlApi* gl=get?get():0;
    if(!gl || gl->version!=3){api->lib_close(handle);return -1;}
    if(hardware<0) {
        hardware=0;int probe=api->lib_open("/SDOS/DRIVERS/GPU/RADEON.LIB");
        int (*query)(struct RadeonInfo*,unsigned)=probe>0?api->lib_get_export(probe,"gpu_query"):0;
        struct RadeonInfo info;
        if(query && !query(&info,sizeof(info)) && info.supported_chip)hardware=1;
        if(probe>0)api->lib_close(probe);
    }
    int radeon_handle=-1;struct SdGlDevice device={0};struct RadeonHwReport report={0};
    if(hardware) {
        radeon_handle=api->lib_open("/SDOS/DRIVERS/GPU/RADEON.LIB");
        int (*open_device)(const struct KernelApi*,unsigned,unsigned,struct SdGlDevice*,struct RadeonHwReport*,unsigned)=
            radeon_handle>0?api->lib_get_export(radeon_handle,"radeon_shader_open"):0;
        api->print("Starting Radeon command processor and GCN shader self-test...\n");
        if(!open_device || open_device(api,480,300,&device,&report,sizeof(report))) {
            api->print(*report.stage?report.stage:"Missing Radeon hardware exports");api->print("\nUse GPU SHADER TEST -o /gpu-shader.txt for a report.\n");
            if(radeon_handle>0)api->lib_close(radeon_handle);api->lib_close(handle);return -1;
        }
    }
    struct VideoInfo prior;api->video_get_info(&prior);
    int w,h;gui_load_resolution(api,&w,&h);
    if(prior.mode==VIDEO_MODE_TEXT && gui_enter_graphics_mode(api,w,h)) {
        if(device.version)device.close(device.state);if(radeon_handle>0)api->lib_close(radeon_handle);
        api->lib_close(handle);return -1;
    }
    int own_desktop=prior.mode==VIDEO_MODE_TEXT && api->desktop_start && !api->desktop_start(1);
    struct GuiCanvas canvas;gui_canvas_init(&canvas,api,w,h);
    unsigned size=gui_frame_pixel_count(&canvas);u8* original=canvas.current_fb;
    u8* storage=0;u8* pixels=0;unsigned short* depth=0;int rc=-1,saved=0;
    if(!canvas.use_backbuffer || !size || size>GUI_FRAMEBUFFER_SLOT_BYTES)goto cleanup;
    storage=api->mem_alloc(size*3);pixels=api->mem_alloc(480*300);depth=api->mem_alloc(480*300*2);
    if(!storage || !pixels || !depth)goto cleanup;
    for(unsigned i=0;i<size;i++){storage[i]=storage[size+i]=0;storage[size*2+i]=original[i];}
    saved=1;
    canvas.fb=storage;canvas.current_fb=storage+size;gui_sync_mouse_bounds(&canvas);
    struct GuiWindowFrame window;gui_window_init_centered(&window,&canvas,24,24,140,90,
        hardware?(three_d?"OpenGL 3D - RADEON GCN":"OpenGL 2D - RADEON GCN"):(three_d?"OpenGL 3D - SOFTWARE":"OpenGL 2D - SOFTWARE"),16,24);
    window.w=gui_min_int(window.w,484);window.h=gui_min_int(window.h,334);
    window.x=(canvas.view_w-window.w)/2;window.y=(canvas.view_h-window.h)/2;
    struct SdGlContext context;if(gl->create(&context,pixels,depth,480,300))goto cleanup;
    if(device.version && gl->attachDevice(&context,&device))goto cleanup;
    gl->glClearColor3ub(&context,8,12,25);
    struct PyGuiClock clock={0};struct GpuTiming timing={0};
    unsigned last=0;int first_frame=1;u8 buttons=0;
    int dragging=0,dx=0,dy=0,mx=canvas.screen_w/2,my=canvas.screen_h/2;
    for(;;) {
        struct GuiMouseInput mouse;int moved=0;
        if(!gui_mouse_sample(&canvas,api,buttons,&mouse)) {
            moved=mouse.screen_x!=mx || mouse.screen_y!=my || mouse.buttons!=buttons;
            mx=mouse.screen_x;my=mouse.screen_y;buttons=mouse.buttons;
            if(mouse.left_pressed && gui_window_hit_close_frame(mouse.view_x,mouse.view_y,&window))break;
            if(mouse.left_pressed && gui_window_hit_title_frame(mouse.view_x,mouse.view_y,&window)) {
                dragging=1;dx=mouse.view_x-window.x;dy=mouse.view_y-window.y;
            }
            if(!(buttons&1))dragging=0;
            if(dragging){window.x=mouse.view_x-dx;window.y=mouse.view_y-dy;gui_window_clamp_frame(&canvas,&window);}
        }
        char key=api->read_char_nonblock();if(key==27 || key=='q' || key=='Q')break;
        unsigned now=milliseconds(api,&clock);
        /* Legacy clock fallback must finish calibration before animation. */
        if(!api->uptime_ms && clock.phase<3){gui_idle(api);continue;}
        if(!timing.started)gpu_timing_start(&timing,now);
        int frame=first_frame || now-last>=33U;
        if(frame) {
            unsigned animation=gpu_animation_tick(&timing,now);
            gl->glClear(&context,SDGL_COLOR_BUFFER_BIT|SDGL_DEPTH_BUFFER_BIT);
            if(three_d)cube(gl,&context,animation);else dvd(gl,&context,animation);
            if(gl->glFinish(&context))goto cleanup;
            last=now;first_frame=0;
        }
        if(frame || moved) {
            gui_clear(&canvas,17);gui_window_draw_frame(&canvas,&window);
            int x0=gui_map_x(&canvas,window.x+2),y0=gui_map_y(&canvas,window.y+16);
            int cw=gui_map_x(&canvas,window.x+window.w-2)-x0,ch=gui_map_y(&canvas,window.y+window.h-18)-y0;
            for(int y=0;y<ch;y++) {
                const u8* source=pixels+(y*300/ch)*480;
                u8* dest=canvas.fb+(y0+y)*canvas.screen_w+x0;
                if(cw==480)for(int x=0;x<cw;x++)dest[x]=source[x];
                else {
                    int sx=0,step=0;
                    for(int x=0;x<cw;x++) {
                        dest[x]=source[sx];step+=480;
                        while(step>=cw){step-=cw;sx++;}
                    }
                }
            }
            gpu_status_draw(&canvas,&window,&timing,hardware);
            gui_draw_mouse(&canvas,mx,my);gui_present(&canvas);
            if(frame)gpu_frame_presented(&timing,milliseconds(api,&clock));
        }
        if(api->net_poll)api->net_poll();
        gui_idle(api);
    }
    rc=0;
cleanup:
    gui_canvas_close(&canvas);
    if(device.version) {
        if(device.close(device.state))rc=-1;
        int (*status)(struct RadeonHwReport*,unsigned)=api->lib_get_export(radeon_handle,"radeon_hw_status");
        if(status)status(&report,sizeof(report));
    }
    if(own_desktop)api->desktop_start(0);
    if(prior.mode==VIDEO_MODE_TEXT){api->video_set_mode(VIDEO_MODE_TEXT);api->clear();}
    else if(saved && !canvas.managed) {
        for(unsigned i=0;i<size;i++)original[i]=storage[size*2+i];
        api->video_blit_frame(original,canvas.screen_w);
    }
    if(depth)api->mem_free(depth);
    if(pixels)api->mem_free(pixels);
    if(storage)api->mem_free(storage);
    if(radeon_handle>0)api->lib_close(radeon_handle);
    if(hardware && rc){api->print(report.stage);api->print("\n");}
    api->lib_close(handle);return rc;
}
