/* Stops, restarts, disables and lists the drivers in /SDOS/DRIVERS. */
#include "driver_manager.h"
#include "kernel_api.h"
#include "net_dispatch.h"
#include "audio.h"
#include "../users/users.h"
#include "fat32.h"

static char lower(char c){return c>='A'&&c<='Z'?(char)(c+32):c;}
static int same(const char* a,const char* b){
    while(*a&&lower(*a)==lower(*b)){a++;b++;}
    return lower(*a)==lower(*b);
}
static int is_driver(const char* path){
    const char* prefix="/sdos/drivers/";
    while(*prefix&&lower(*path)==*prefix){path++;prefix++;}
    return !*prefix;
}
/* Handle of the next driver from *slot on, 0 after the last one. */
static int next_driver(u32* slot,const char** path){
    int handle;
    while((handle=kernel_api_lib_slot((*slot)++,path))>=0)if(handle&&is_driver(*path))return handle;
    return 0;
}
void driver_shutdown_all(void){
    const char* path;u32 slot=0;int handle;
    while((handle=next_driver(&slot,&path))!=0){
        driver_shutdown_fn stop=(driver_shutdown_fn)kernel_api_lib_get_export(handle,"driver_shutdown");
        if(stop)(void)stop();
    }
}
/* DRIVER_OFF_FILE: one driver file per line, # starts a comment. Read once. */
#define OFF_MAX 8U
static char off[OFF_MAX][128];
static u32 off_count;static int off_read;
static void off_load(void){
    static char text[1536];usize size=0;
    if(off_read)return;
    off_read=1;
    users_fs_internal(1);
    int rc=fat32_read_file(DRIVER_OFF_FILE,text,sizeof(text)-1U,&size);
    users_fs_internal(-1);
    if(rc||size>=sizeof(text))return;
    for(usize i=0;i<size&&off_count<OFF_MAX;){
        usize n=0;char* out=off[off_count];
        while(i<size&&text[i]!='\n'){if(text[i]!='\r'&&n+1U<sizeof(off[0]))out[n++]=text[i];i++;}
        i++;out[n]=0;
        if(is_driver(out))off_count++;
    }
}
static int off_save(void){
    static char text[1536];usize n=0;
    const char* head="# Drivers that DRIVER DISABLE has switched off\n";
    while(*head)text[n++]=*head++;
    for(u32 i=0;i<off_count;i++){for(const char* s=off[i];*s;s++)text[n++]=*s;text[n++]='\n';}
    users_fs_internal(1);
    int rc=fat32_write_file(DRIVER_OFF_FILE,text,n);
    users_fs_internal(-1);
    return rc;
}
int driver_is_disabled(const char* path){
    off_load();
    for(u32 i=0;i<off_count;i++)if(same(path,off[i]))return 1;
    return 0;
}
static int off_set(const char* path,int disable){
    u32 i=0;off_load();
    while(i<off_count&&!same(path,off[i]))i++;
    if(disable){
        if(i<off_count)return 0;
        if(i==OFF_MAX)return DRIVER_LIMIT;
        usize n=0;for(;path[n]&&n+1U<sizeof(off[0]);n++)off[i][n]=path[n];
        off[i][n]=0;off_count++;
    }else if(i<off_count){
        off_count--;
        for(usize n=0;n<sizeof(off[0]);n++)off[i][n]=off[off_count][n];
    }
    return 0;
}
void driver_apply_disabled(void){
    const char* path;u32 slot=0;int handle;char status[96];
    while((handle=next_driver(&slot,&path))!=0){
        if(!driver_is_disabled(path)||!net_has_driver(path))continue;
        driver_shutdown_fn stop=(driver_shutdown_fn)kernel_api_lib_get_export(handle,"driver_shutdown");
        if(stop)(void)net_switch_driver(path,stop,1,status,sizeof(status));
    }
}
int driver_control(u32 operation,void* request,usize size){
    struct DriverRequest* r=request;const char* path=0;u32 slot=0,index=0;int handle;
    if(!r||size<sizeof(*r)||r->size!=sizeof(*r)||operation<DRIVER_LIST||operation>DRIVER_ENABLE)return DRIVER_INVALID;
    if(operation!=DRIVER_LIST){
        u32 uid=0,groups=0;
        if(!users_identity(&uid,&groups)||(uid&&!(groups&1U)))return DRIVER_PERMISSION;
        r->path[sizeof(r->path)-1U]=0;
    }
    while((handle=next_driver(&slot,&path))!=0)
        if(operation==DRIVER_LIST?index++==r->index:same(path,r->path))break;
    if(!handle)return operation==DRIVER_LIST?1:DRIVER_NOT_LOADED;
    driver_shutdown_fn stop=(driver_shutdown_fn)kernel_api_lib_get_export(handle,"driver_shutdown");
    r->status[0]=0;
    if(operation==DRIVER_LIST){
        u32 i=0;for(;path[i]&&i+1U<sizeof(r->path);i++)r->path[i]=path[i];
        r->path[i]=0;r->flags=stop?DRIVER_CAN_STOP:0;
        if(stop&&(net_has_driver(path)||audio_has_driver(path)))r->flags|=DRIVER_CAN_RESET;
        if(driver_is_disabled(path))r->flags|=DRIVER_IS_OFF;
        return 0;
    }
    if(!stop)return DRIVER_UNSUPPORTED;
    int net=net_has_driver(path);
    if(!net&&!audio_has_driver(path))return DRIVER_UNSUPPORTED;
    if(operation==DRIVER_RESET){
        if(driver_is_disabled(path))return DRIVER_OFF;
        return net?net_reset_driver(path,stop,r->status,sizeof(r->status)):audio_reset_driver(path,stop);
    }
    int disable=operation==DRIVER_DISABLE;
    if(disable==driver_is_disabled(path))return 0;
    int rc=off_set(path,disable);if(rc)return rc;
    rc=net?net_switch_driver(path,stop,disable,r->status,sizeof(r->status)):audio_switch_driver(path,stop,disable);
    if(rc==DRIVER_BUSY){(void)off_set(path,!disable);return rc;}
    if(off_save()){
        const char* text="it could not be saved and holds until the next restart";
        usize n=0;for(;text[n]&&n+1U<sizeof(r->status);n++)r->status[n]=text[n];
        r->status[n]=0;
    }
    return rc;
}
