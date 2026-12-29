#include "fs_metadata.h"
#include "storage_api.h"
#include "ipc_api.h"
#include "sdosappbox_api.h"
struct DesktopFile {char name[256],path[512],command[1024],icon[512],app[64],key[32];int directory,shortcut;usize size;struct BrowserBitmap bitmap;int icon_tried,cell,kept,free,x,y;};      /* from cell on: desktop_places.h */
static struct DesktopFile* desktop_files;
static int desktop_count,desktop_page;
static int icon_picture=80,icon_loaded=80,icon_smooth=1;     /* pixels of a picture: as shown, as read */
static const char* desktop_notice="";
/* Icons without files: the apps of SDOSAppBox tell its service about them. */
static struct AppBoxCall desktop_call;
static u32 desktop_app_state;static int desktop_app_service;
static int desktop_app_ask(const struct KernelApi* a,u32 index){
    appbox_message(&desktop_call,APPBOX_ICON_LIST,"");desktop_call.m.index=index;
    return appbox_call(a,&desktop_call,300);
}
/* 1: other icons than those shown. Does not wait long: the service may be busy. */
static int desktop_apps_changed(const struct KernelApi* a){
    int rc=desktop_app_ask(a,0xffffffffU);
    if(rc==APPBOX_NO_SERVICE){int gone=desktop_app_service;desktop_app_service=0;return gone;}
    if(rc!=APPBOX_NOT_FOUND)return 0;
    return !desktop_app_service||desktop_call.m.number!=desktop_app_state;
}
static int suffix_ci(const char* text,const char* suffix){
    int n=0,k=0;while(text[n])n++;while(suffix[k])k++;if(n<k)return 0;
    for(int i=0;i<k;i++)if((text[n-k+i]|32)!=(suffix[i]|32))return 0;
    return 1;
}
static int shortcut_parse(const char* data,struct DesktopFile* f){
    f->command[0]=f->icon[0]=0;
    while(*data){const char* line=data;while(*data&&*data!='\n')data++;const char* end=data;if(*data)data++;
        while(line<end&&(*line==' '||*line=='\t'))line++;
        while(end>line&&(end[-1]=='\r'||end[-1]==' '||end[-1]=='\t'))end--;
        if(line==end||*line=='#'||*line==';'||*line=='[')continue;
        const char* eq=line;while(eq<end&&*eq!='=')eq++;if(eq==end)continue;
        const char* keyend=eq;while(keyend>line&&(keyend[-1]==' '||keyend[-1]=='\t'))keyend--;
        char key[16];usize kn=keyend-line;if(kn>=sizeof(key))continue;for(usize i=0;i<kn;i++)key[i]=line[i];key[kn]=0;
        const char* val=eq+1;while(val<end&&(*val==' '||*val=='\t'))val++;
        char* dest=0;usize cap=0;
        if(desk_equal(key,"command")){dest=f->command;cap=sizeof(f->command);}
        if(desk_equal(key,"icon")){dest=f->icon;cap=sizeof(f->icon);}
        if(dest){usize n=end-val;if(n>=cap)return -1;for(usize i=0;i<n;i++)dest[i]=val[i];dest[n]=0;}
    }
    return f->command[0]?0:-1;
}
static void desktop_files_discard(const struct KernelApi* a,struct DesktopFile* files,int count){
    for(int i=0;i<count;i++){if(files[i].bitmap.pixels)a->mem_free(files[i].bitmap.pixels);if(files[i].bitmap.alpha)a->mem_free(files[i].bitmap.alpha);}
    if(files)a->mem_free(files);
}
static void desktop_files_free(const struct KernelApi* a){
    desktop_files_discard(a,desktop_files,desktop_count);
    desktop_files=0;desktop_count=0;
}
static void desktop_file_icon(const struct KernelApi* a,struct DesktopFile* f);
/* Explicit refresh only: the ABI has no cheap directory change notification.
   Boolean fs_list_dir cannot distinguish an I/O failure from an empty folder. */
static struct DesktopFile* desktop_file_add(const struct KernelApi* a,struct DesktopFile** list,usize* capacity,int* n){
    if((usize)*n==*capacity){
        usize next=*capacity?*capacity*2:16;
        if(next<*capacity||next>2147483647U||next>(usize)-1/sizeof(**list))return 0;
        struct DesktopFile* data=a->mem_alloc(next*sizeof(*data));
        if(!data)return 0;
        for(int i=0;i<*n;i++)data[i]=(*list)[i];
        if(*list)a->mem_free(*list);
        *list=data;*capacity=next;
    }
    struct DesktopFile* f=&(*list)[(*n)++];*f=(struct DesktopFile){0};return f;
}
static int desktop_files_refresh(const struct KernelApi* a){
    struct DesktopFile* fresh=0;usize capacity=0;int n=0;
    const char* error="Desktop read failed; keeping icons. Press R to retry.";
    if(!a->storage_control||!a->mem_alloc||!a->mem_free)goto failed;
    for(u32 index=0;;index++){
        struct FsReadDirRequest request={.size=sizeof(request),.index=index};
        desk_copy(request.path,SDOS_DESKTOP,sizeof(request.path));
        int rc=a->storage_control(STORAGE_FS_READ_DIR,&request,sizeof(request));
        if(rc==STORAGE_END)break;
        if(rc!=STORAGE_OK)goto failed;
        struct FsDirEntry e=request.entry;
        if(!e.name[0]||e.name[sizeof(e.name)-1]||index==0xFFFFFFFFU)goto failed;
        if(desk_equal(e.name,".")||desk_equal(e.name,".."))continue;
        struct DesktopFile* f=desktop_file_add(a,&fresh,&capacity,&n);
        if(!f){error="Desktop: not enough memory. Press R to retry.";goto failed;}
        desk_copy(f->name,e.name,sizeof(f->name));f->directory=e.is_directory;f->size=e.size;
        desk_copy(f->path,SDOS_DESKTOP "/",sizeof(f->path));usize k=sizeof(SDOS_DESKTOP);desk_copy(f->path+k,e.name,sizeof(f->path)-k);
        f->shortcut=!f->directory&&suffix_ci(f->name,".shortcut");
        if(f->shortcut&&e.size<=4096){char data[4097];usize got=0;
            if(!a->fs_read_file||a->fs_read_file(f->path,data,4096,&got)||got!=e.size)goto failed;
            data[got]=0;if(shortcut_parse(data,f))f->command[0]=0;
        }
    }
    int asked;
    for(u32 index=0;!(asked=desktop_app_ask(a,index));index++){
        struct DesktopFile* f=desktop_file_add(a,&fresh,&capacity,&n);
        if(!f){error="Desktop: not enough memory. Press R to retry.";goto failed;}
        const struct AppBoxMessage* m=&desktop_call.m;f->shortcut=1;
        desk_copy(f->name,m->name,sizeof(f->name));desk_copy(f->icon,m->icon,sizeof(f->icon));
        desk_copy(f->app,m->id,sizeof(f->app));desk_copy(f->key,m->key,sizeof(f->key));
        /* Not a path: only tells them apart. */
        desk_copy(f->path,m->id,sizeof(f->path));int k=0;while(f->path[k])k++;f->path[k++]='\n';desk_copy(f->path+k,m->key,sizeof(f->path)-k);
    }
    if(asked==APPBOX_BUSY||asked==APPBOX_FAILED){error="SDOSAppBox is busy; keeping icons. Press R to retry.";goto failed;}
    desktop_app_service=asked==APPBOX_NOT_FOUND;desktop_app_state=desktop_call.m.number;
    for(int i=1;i<n;i++){struct DesktopFile item=fresh[i];int j=i;
        while(j){const char* x=fresh[j-1].name;const char* y=item.name;while(*x&&*x==*y){x++;y++;}if((u8)*x<=(u8)*y)break;fresh[j]=fresh[j-1];j--;}
        fresh[j]=item;}
    /* Finish all fallible snapshot work before transferring any cached pixels.
       Missing optional icons retain their old bitmap, or use the built-in icon. */
    for(int i=0;i<n;i++)desktop_file_icon(a,&fresh[i]);
    for(int i=0;i<n;i++)if(fresh[i].icon[0]&&!fresh[i].bitmap.pixels){
        for(int j=0;j<desktop_count;j++)if(desk_equal(fresh[i].path,desktop_files[j].path)){
            fresh[i].bitmap=desktop_files[j].bitmap;
            desktop_files[j].bitmap=(struct BrowserBitmap){0};break;
        }
    }
    desktop_files_free(a);desktop_files=fresh;desktop_count=n;desktop_notice="";
    return 1;
failed:
    desktop_files_discard(a,fresh,n);desktop_notice=error;return 0;
}
static void desktop_file_icon(const struct KernelApi* a,struct DesktopFile* f){
    if(f->icon_tried)return;
    f->icon_tried=1;if(!f->icon[0])return;
    usize size=0,n=0;
    if(!a->fs_get_file_size||!a->fs_read_file||!a->lib_open||!a->lib_get_export||!a->lib_close||
       a->fs_get_file_size(f->icon,&size)||size<8||size>4*1024*1024)return;
    u8* data=a->mem_alloc(size);if(!data)return;
    if(!a->fs_read_file(f->icon,data,size,&n)&&n==size){
        const char* lib=data[0]==137?"/SDOS/LIBS/MEDIA/IMAGE/PNG.LIB":data[0]==255?"/SDOS/LIBS/MEDIA/IMAGE/JPG.LIB":0;
        int h=lib?a->lib_open(lib):0;
        if(h>0){int (*decode)(const struct KernelApi*,const u8*,usize,u32,u32,struct BrowserBitmap*)=(void*)a->lib_get_export(h,"image_decode_scaled");
            if(!decode||decode(a,data,size,(u32)icon_picture,(u32)icon_picture,&f->bitmap)||!f->bitmap.pixels||!f->bitmap.width||!f->bitmap.height){
                if(f->bitmap.pixels)a->mem_free(f->bitmap.pixels);
                if(f->bitmap.alpha)a->mem_free(f->bitmap.alpha);
                f->bitmap=(struct BrowserBitmap){0};}
            else if(icon_smooth)bitmap_enlarge(a,&f->bitmap,icon_picture);
            a->lib_close(h);}
    }a->mem_free(data);
}
static int desktop_command(const struct KernelApi* a,const char* command){
    char program[512],path[512];int n=0;char quote=0;while(*command==' ')command++;
    const char* whole=command;if(*command=='"'||*command=='\'')quote=*command++;
    while(*command&&(quote?*command!=quote:*command!=' '&&*command!='\t')){if(n+1>=(int)sizeof(program))return -1;program[n++]=*command++;}
    program[n]=0;if(quote){if(*command!=quote)return -1;command++;}while(*command==' '||*command=='\t')command++;
    if(desk_equal(program,"TEXT")||desk_equal(program,"text")){a->desktop_start(DESKTOP_REQUEST_TEXT);return 0;}
    static const char* roots[]={"/SDOS/GUI/APPS/","/SDOS/GUI/CORE/","/SDOS/GUI/GAMES/","/SDOS/GUI/TEST/"};
    int found=0;
    if(program[0]=='/'||program[0]=='~'){
        if(sdos_expand_home_for(a,program,path,sizeof(path)))return -1;
        found=a->fs_is_file(path);
    }else for(unsigned i=0;i<sizeof(roots)/sizeof(roots[0]);i++){
        desk_copy(path,roots[i],sizeof(path));int k=0;while(path[k])k++;
        if(k+n+5>=(int)sizeof(path))continue;
        desk_copy(path+k,program,sizeof(path)-k);
        if(!suffix_ci(path,".bin"))desk_copy(path+k+n,".BIN",5);
        if(a->fs_is_file(path)){found=1;break;}
    }
    if(found){int gui=0;const char* prefix="/SDOS/GUI/";int i=0;while(prefix[i]&&path[i]==prefix[i])i++;gui=!prefix[i];
        if(gui)return a->proc_spawn(path,command,1);}
    char args[1100];desk_copy(args,"-c ",sizeof(args));desk_copy(args+3,whole,sizeof(args)-3);
    return a->proc_spawn("/SDOS/GUI/CORE/GUI_TERM.BIN",args,1);
}
static int desktop_file_open(const struct KernelApi* a,int index){
    if(index<0||index>=desktop_count)return -1;
    struct DesktopFile* f=&desktop_files[index];
    if(f->app[0]){
        appbox_message(&desktop_call,APPBOX_OPEN,f->app);desk_copy(desktop_call.m.key,f->key,sizeof(desktop_call.m.key));
        if(appbox_call(a,&desktop_call,20000))return -1;
        if(!(desktop_call.m.flags&APPBOX_TERMINAL))return appbox_run(a,&desktop_call,f->app,f->key,"");
        /* Only names that the service has checked: the app must not write commands for this terminal. */
        char command[160];const char* parts[]={"-c APPBOX OPEN ",f->app," ",f->key};int k=0;
        for(int i=0;i<4;i++)for(const char* s=parts[i];*s&&k+1<(int)sizeof(command);s++)command[k++]=*s;
        command[k]=0;return a->proc_spawn("/SDOS/GUI/CORE/GUI_TERM.BIN",command,1);
    }
    if(f->shortcut)return f->command[0]?desktop_command(a,f->command):-1;
    if(f->directory)return a->proc_spawn("/SDOS/GUI/APPS/FILES.BIN",f->path,1);
    if(!suffix_ci(f->path,".bin"))return a->proc_spawn("/SDOS/GUI/APPS/OPEN.BIN",f->path,1);
    char command[1100];int k=0;
    const char* prefix=suffix_ci(f->path,".bin")?"":"TEXTEDIT ";while(*prefix)command[k++]=*prefix++;
    command[k++]='"';for(int i=0;f->path[i];i++){if(f->path[i]=='"')return -1;command[k++]=f->path[i];}command[k++]='"';command[k]=0;
    return desktop_command(a,command);
}
