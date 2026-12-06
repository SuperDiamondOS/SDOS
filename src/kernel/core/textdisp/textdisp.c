#include "textdisp.h"
#include "fat32.h"
#include "kernel_api.h"
#define MAX_TEXT_DRIVERS 8
static struct {
    struct TextDisplayInfo info;
    int handle;
    textdisp_present_fn present;
} drivers[MAX_TEXT_DRIVERS];
static usize count;
static int initialized;
static int equal(const char* a,const char* b) {
    while(*a && *b){char x=*a++,y=*b++;if(x>='a'&&x<='z')x-=32;if(y>='a'&&y<='z')y-=32;if(x!=y)return 0;}
    return *a==*b;
}
void textdisp_refresh(void) {
    terminal_set_text_backend(0);
    for(usize i=0;i<count;i++)kernel_api_lib_close(drivers[i].handle);
    count=0;initialized=1;
    struct FsDirEntry file;struct TextDisplayFrame frame;terminal_text_frame(&frame,1);
    for(usize i=0;count<MAX_TEXT_DRIVERS && fat32_list_dir("/SDOS/DRIVERS/TEXTDISP",i,&file);i++) {
        if(file.is_directory)continue;
        char path[320]="/SDOS/DRIVERS/TEXTDISP/";usize p=sizeof("/SDOS/DRIVERS/TEXTDISP/")-1,n=0;
        while(file.name[n] && p+1<sizeof(path))path[p++]=file.name[n++];path[p]=0;
        int h=kernel_api_lib_open(path);if(h<=0)continue;
        u32 (*version)(void)=kernel_api_lib_get_export(h,"textdisp_api");
        int (*probe)(const struct TextDisplayFrame*)=kernel_api_lib_get_export(h,"textdisp_probe");
        textdisp_present_fn present=kernel_api_lib_get_export(h,"textdisp_present");
        if(!version||version()!=TEXTDISP_ABI||!probe||!present){kernel_api_lib_close(h);continue;}
        n=0;while(file.name[n] && file.name[n]!='.' && n<31){drivers[count].info.name[n]=file.name[n];n++;}
        drivers[count].info.name[n]=0;drivers[count].info.available=probe(&frame);drivers[count].info.active=0;
        drivers[count].handle=h;drivers[count].present=present;count++;
    }
    for(usize i=0;i<count;i++)if(drivers[i].info.available){textdisp_set_active(drivers[i].info.name);break;}
}
int textdisp_get_info(usize index,struct TextDisplayInfo* out) {
    if(!initialized)textdisp_refresh();
    if(!out||index>=count)return 0;*out=drivers[index].info;return 1;
}
int textdisp_set_active(const char* name) {
    if(!initialized)textdisp_refresh();
    if(!name)return -1;
    for(usize i=0;i<count;i++)if(equal(name,drivers[i].info.name) && drivers[i].info.available) {
        for(usize j=0;j<count;j++)drivers[j].info.active=(i==j);
        terminal_set_text_backend(drivers[i].present);return 0;
    }
    return -1;
}
