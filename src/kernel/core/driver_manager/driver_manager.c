/* Stops, restarts and lists the drivers in /SDOS/DRIVERS. */
#include "driver_manager.h"
#include "kernel_api.h"
#include "net_dispatch.h"
#include "audio.h"
#include "../users/users.h"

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
int driver_control(u32 operation,void* request,usize size){
    struct DriverRequest* r=request;const char* path=0;u32 slot=0,index=0;int handle;
    if(!r||size<sizeof(*r)||r->size!=sizeof(*r)||(operation!=DRIVER_LIST&&operation!=DRIVER_RESET))return DRIVER_INVALID;
    if(operation==DRIVER_RESET){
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
        return 0;
    }
    if(!stop)return DRIVER_UNSUPPORTED;
    if(net_has_driver(path))return net_reset_driver(path,stop,r->status,sizeof(r->status));
    if(audio_has_driver(path))return audio_reset_driver(path,stop);
    return DRIVER_UNSUPPORTED;
}
