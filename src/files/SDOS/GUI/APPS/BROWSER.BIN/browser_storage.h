#include "user_home.h"
#define BROWSER_STORAGE_LIMIT 131072U
#define BROWSER_STORAGE_ORIGINS 32U
#define BROWSER_STORAGE_DIRECTORY SDOS_BROWSER_DATA "/storage"
struct BrowserStorageEntry {
    struct BrowserStorageEntry* next;
    char origin[512],path[128];
    char* value;
    usize length;
    int session;
    unsigned tab;
};
static struct BrowserStorageEntry* browser_stores;
static unsigned browser_store_count;
static unsigned browser_storage_tab;
static usize storage_length(const char* text,usize cap){usize n=0;while(n<cap&&text[n])n++;return n;}
static int storage_equal(const char* a,const char* b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static void storage_path(const char* origin,char path[128]) {
    u32 a=2166136261U,b=0x9E3779B9U;usize n=0;
    for(const char* s=origin;*s;s++){a=(a^(u8)*s)*16777619U;b=(b^(u8)*s)*0x85EBCA6BU;}
    const char* prefix=BROWSER_STORAGE_DIRECTORY "/";while(*prefix)path[n++]=*prefix++;
    const char* hex="0123456789ABCDEF";
    for(int i=7;i>=0;i--)path[n++]=hex[(a>>(i*4))&15];
    for(int i=7;i>=0;i--)path[n++]=hex[(b>>(i*4))&15];
    path[n++]='.';path[n++]='J';path[n++]='S';path[n++]='N';path[n]=0;
}
static struct BrowserStorageEntry* storage_open(const struct KernelApi* api,const char* origin,int session) {
    for(struct BrowserStorageEntry* e=browser_stores;e;e=e->next)if(e->session==session&&(!session||e->tab==browser_storage_tab)&&storage_equal(e->origin,origin))return e;
    usize origin_size=storage_length(origin,512);if(origin_size>=512||!origin_size||browser_store_count>=BROWSER_STORAGE_ORIGINS)return 0;
    struct BrowserStorageEntry* e=api->mem_alloc(sizeof(*e));if(!e)return 0;
    for(usize i=0;i<sizeof(*e);i++)((u8*)e)[i]=0;
    for(usize i=0;i<=origin_size;i++)e->origin[i]=origin[i];e->session=session;e->tab=browser_storage_tab;storage_path(origin,e->path);
    if(!session&&api->fs_is_file&&api->fs_is_file(e->path)){
        usize size=0,got=0;
        if(!api->fs_get_file_size||!api->fs_read_file||api->fs_get_file_size(e->path,&size)||size>BROWSER_STORAGE_LIMIT+origin_size+1||size<origin_size+3)goto failed;
        char* file=api->mem_alloc(size+1);if(!file)goto failed;
        if(api->fs_read_file(e->path,file,size,&got)||got!=size){api->mem_free(file);goto failed;}
        /* A filename hash is only an index. Never read or overwrite a colliding
           origin's data, even if a user edited the backing file manually. */
        for(usize i=0;i<origin_size;i++)if(file[i]!=origin[i]){api->mem_free(file);goto failed;}
        if(file[origin_size]!='\n'){api->mem_free(file);goto failed;}
        e->length=size-origin_size-1;e->value=file;
        for(usize i=0;i<e->length;i++)file[i]=file[i+origin_size+1];file[e->length]=0;
    }else{
        e->value=api->mem_alloc(3);if(!e->value)goto failed;
        e->value[0]='[';e->value[1]=']';e->value[2]=0;e->length=2;
    }
    e->next=browser_stores;browser_stores=e;browser_store_count++;return e;
failed:
    api->mem_free(e);return 0;
}
static int storage_save(const struct KernelApi* api,struct BrowserStorageEntry* e,const char* text){
    usize size=storage_length(text,BROWSER_STORAGE_LIMIT+1);if(size>BROWSER_STORAGE_LIMIT)return -2;
    if(storage_equal(text,e->value))return 0;
    char* copy=api->mem_alloc(size+1);if(!copy)return -2;for(usize i=0;i<=size;i++)copy[i]=text[i];
    if(!e->session){
        if(!api->fs_write_file||!api->fs_mkdir||!api->fs_is_dir){api->mem_free(copy);return -2;}
        sdos_ensure_home(api);if(!api->fs_is_dir(BROWSER_STORAGE_DIRECTORY)&&api->fs_mkdir(BROWSER_STORAGE_DIRECTORY)){api->mem_free(copy);return -2;}
        usize origin_size=storage_length(e->origin,512);char* file=api->mem_alloc(origin_size+1+size);if(!file){api->mem_free(copy);return -2;}
        for(usize i=0;i<origin_size;i++)file[i]=e->origin[i];file[origin_size]='\n';
        for(usize i=0;i<size;i++)file[origin_size+1+i]=copy[i];
        int rc=api->fs_write_file(e->path,file,origin_size+1+size);api->mem_free(file);
        if(rc){api->mem_free(copy);return -2;}
    }
    api->mem_free(e->value);e->value=copy;e->length=size;return 0;
}
static int browser_storage_call(const struct KernelApi* api,const char* origin,int opaque,const char* op,const char* text,const double* numbers,usize count,struct WebReply* reply){
    reply->kind=1;reply->number=-1;
    if(opaque||!origin||storage_equal(origin,"null")||count!=1||!numbers||(numbers[0]!=0&&numbers[0]!=1))return 0;
    struct BrowserStorageEntry* e=storage_open(api,origin,(int)numbers[0]);if(!e)return 0;
    if(storage_equal(op,"storage-load")){reply->kind=2;reply->data=e->value;reply->length=e->length;}
    else if(storage_equal(op,"storage-save"))reply->number=storage_save(api,e,text);
    return 0;
}
static void browser_storage_shutdown(const struct KernelApi* api){
    while(browser_stores){struct BrowserStorageEntry* e=browser_stores;browser_stores=e->next;api->mem_free(e->value);api->mem_free(e);}browser_store_count=0;
}
static void browser_storage_close_tab(const struct KernelApi* api,unsigned tab) {
    struct BrowserStorageEntry** link=&browser_stores;
    while(*link){struct BrowserStorageEntry* e=*link;
        if(e->session&&e->tab==tab){*link=e->next;api->mem_free(e->value);api->mem_free(e);browser_store_count--;}
        else link=&e->next;
    }
}
