#include "user_api.h"
static int prefix(const char* s,const char* p) {
    while(*p) {char c=*s++;if(c>='a'&&c<='z')c-=32;if(c!=*p++)return 0;}return 1;
}
void app_main(const struct KernelApi* api) {
    const char* args=api->get_command_line?api->get_command_line():"";
    struct VideoInfo video;
    if(!api->display_get_count || !api->video_get_info) {api->print("Display API unavailable.\n");return;}
    api->video_get_info(&video);
    if(prefix(args,"USE ")) {
        if(video.mode!=VIDEO_MODE_TEXT) {api->print("Select a display adapter from text mode.\n");return;}
        api->print(api->display_set_active(args+4)==0?"Display selected. Run GUI or DISPLAY TEST.\n":"Display unavailable.\n");
        return;
    }
    if(prefix(args,"TEST")) {
        if(api->video_set_mode_ex(VIDEO_MODE_GFX_320X200X256,640,480)!=0 &&
           api->video_set_mode_ex(VIDEO_MODE_GFX_320X200X256,320,200)!=0) {
            api->print("No test mode is available on the selected adapter.\n");return;
        }
        api->video_get_info(&video);
        api->video_clear(0);
        for(int i=0;i<16;i++) api->video_fill_rect(i*video.width/16,video.height/12,video.width/16,video.height*2/3,(u8)i);
        api->video_draw_text(8,4,15,"SDOS display and palette test");
        api->video_draw_text(8,video.height*49/60,15,"Press any key to return.");
        for(int i=0;i<256;i++) {
            int x=i*video.width/256,right=(i+1)*video.width/256;
            api->video_fill_rect(x,video.height*7/8,right-x,video.height/12,(u8)i);
        }
        (void)api->read_char();
        api->video_set_mode(VIDEO_MODE_TEXT);
        api->print("Display test completed.\n");return;
    }
    for(usize i=0;i<api->display_get_count();i++) {
        struct DisplayAdapterInfo info;
        if(api->display_get_info(i,&info)!=0)continue;
        api->print(info.name);
        api->print(info.available?(info.active?" [active]":" [available]"):" [unavailable]");
        api->print("\n");
    }
    api->print("DISPLAY USE <name> | DISPLAY TEST\n");
    api->print("The listed active adapter supplies the physical framebuffer.\n");
}
