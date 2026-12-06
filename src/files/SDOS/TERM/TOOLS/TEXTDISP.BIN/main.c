#include "user_api.h"
static int prefix(const char* s,const char* p){while(*p){char c=*s++;if(c>='a'&&c<='z')c-=32;if(c!=*p++)return 0;}return 1;}
void app_main(const struct KernelApi* api) {
    const char* args=api->get_command_line();
    if(args && prefix(args,"USE ")) {
        api->print(api->textdisp_set_active(args+4)?"Text display unavailable.\n":"Text display selected.\n");return;
    }
    api->print("TEXTDISP drivers:\n");
    struct TextDisplayInfo info;
    for(usize i=0;api->textdisp_get_info(i,&info);i++) {
        api->print(info.name);api->print(info.active?" [ACTIVE]\n":info.available?" [AVAILABLE]\n":" [NOT PRESENT]\n");
    }
    api->print("TEXTDISP USE <name>\n");
}
