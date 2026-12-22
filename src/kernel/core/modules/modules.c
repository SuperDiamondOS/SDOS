#include "modules.h"
#include "kernel_api.h"
#include "task.h"

extern struct KernelModuleEntry kernel_module_table[];
extern const u32 kernel_module_count;
static volatile int loading;

static int equal(const char* a,const char* b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static int failed(const char* path,void (*print)(const char*),const char* why){
    if(print){print("KERNEL: ");print(path);print(why);print("\n");}
    return -1;
}
static int load(struct KernelModuleEntry* m,void (*print)(const char*)){
    char path[64]=KERNEL_MODULE_DIR;usize n=sizeof(KERNEL_MODULE_DIR)-1;
    for(const char* s=m->name;*s&&n<sizeof(path)-5;s++)path[n++]=*s;
    for(const char* s=".LIB";;s++){path[n++]=*s;if(!*s)break;}
    int handle=kernel_api_lib_open_owned(path,LIB_OWNER_KERNEL);
    if(handle<=0)return failed(path,print," is missing or damaged");
    struct KernelModuleHeader* (*get)(void)=kernel_api_lib_get_export(handle,"kernel_module");
    struct KernelModuleHeader* h=get?get():0;
    if(!h||h->magic!=KERNEL_MODULE_MAGIC||h->abi!=m->abi||
       h->import_count!=m->import_count||h->export_count!=m->export_count){
        kernel_api_lib_close(handle);
        return failed(path,print," belongs to another kernel build; copy both files from the same image");
    }
    for(u32 i=0;i<m->import_count;i++)h->imports[i]=m->imports[i];
    for(u32 i=0;i<m->export_count;i++)m->exports[i]=h->exports[i];
    m->loaded=1;return 0;
}
int kernel_module_load(const char* name,void (*print)(const char*)){
    for(u32 i=0;i<kernel_module_count;i++){
        struct KernelModuleEntry* m=&kernel_module_table[i];
        if(!equal(m->name,name))continue;
        /* Reading the file may switch tasks. */
        while(!m->loaded&&__sync_lock_test_and_set(&loading,1))task_yield();
        if(m->loaded)return 0;
        int rc=load(m,print);
        __sync_lock_release(&loading);return rc;
    }
    return failed(name,print,": no such kernel module");
}
