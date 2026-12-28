#include "kernel_boot.h"
#include "fat32.h"
#include "users.h"
#include "volume.h"
#include "task.h"
#include "fs_dispatch.h"
/* Absent in BOOT2/minimal boot test targets. Only the full kernel has modules. */
extern int kernel_module_load(const char* name,void (*print)(const char*)) __attribute__((weak));
extern int sdfs_module_prepare(void (*print)(const char*)) __attribute__((weak));
extern int sdfs_mount_boot(void (*print)(const char*)) __attribute__((weak));
extern const char* sdfs_mount_io_error(void) __attribute__((weak));
extern const char* users_init_error(void) __attribute__((weak));
extern void remote_dbg_configure(const char* host,usize length) __attribute__((weak));
extern void remote_dbg_start(void) __attribute__((weak));
extern void kernel_api_start_disk_cache(void) __attribute__((weak));

static void data_io_error(void (*print)(const char*)){
    const char* reason=sdfs_mount_io_error?sdfs_mount_io_error():0;
    if(reason){print(reason);print("\n");}
}

static void copy(char* out,const char* in,usize capacity) {
    usize n=0;while(in[n]&&n+1<capacity){out[n]=in[n];n++;}out[n]=0;
}
static int space(char c){return c==' '||c=='\t';}
static void trim(const char** first,const char** last) {
    while(*first<*last&&space(**first))++*first;
    while(*last>*first&&space((*last)[-1]))--*last;
}
static int key_equal(const char* first,const char* last,const char* key) {
    while(first<last&&*key){char c=*first++;if(c>='A'&&c<='Z')c+=32;if(c!=*key++)return 0;}
    return first==last&&!*key;
}
struct BootConfig { char startup[128], recovery[128]; };
static void boot_config(struct BootConfig* config,void (*print)(const char*)) {
    char raw[4096];usize size=0;
    copy(config->startup,KERNEL_STARTUP_PATH,sizeof(config->startup));
    config->recovery[0]=0;
    if(fat32_read_file("/SDOS/CONFIG/KERNEL.INI",raw,sizeof(raw)-1,&size)||!size)return;
    if(size>=sizeof(raw))return;
    raw[size]=0;const char* p=raw;
    while(*p) {
        const char* first=p;while(*p&&*p!='\n'&&*p!='\r')p++;
        const char* last=p;while(*p=='\n'||*p=='\r')p++;
        trim(&first,&last);if(first==last||*first=='#'||*first==';')continue;
        const char* eq=first;while(eq<last&&*eq!='=')eq++;
        if(eq==last)continue;
        const char* key_end=eq;trim(&first,&key_end);
        if(key_equal(first,key_end,"remote_debug")){
            /* remote_debug=HOST[:PORT] (see remote_dbg.c); empty disables. */
            first=eq+1;trim(&first,&last);
            if(last-first>=2&&*first=='"'&&last[-1]=='"'){first++;last--;}
            if(remote_dbg_configure)remote_dbg_configure(first,(usize)(last-first));
            continue;
        }
        int recovery=key_equal(first,key_end,"recovery_bin");
        if(!recovery&&!key_equal(first,key_end,"startup"))continue;
        char* path=recovery?config->recovery:config->startup;
        usize capacity=sizeof(config->startup);
        first=eq+1;trim(&first,&last);
        if(last-first>=2&&*first=='"'&&last[-1]=='"'){first++;last--;trim(&first,&last);}
        usize n=(usize)(last-first);
        if(recovery&&!n){path[0]=0;continue;}
        int invalid=!n||n>=capacity||*first!='/';
        for(const char* c=first;c<last;c++)if((u8)*c<32||*c=='\\'||*c==':')invalid=1;
        if(invalid){
            if(recovery){path[0]=0;print("Invalid KERNEL.INI RECOVERY_BIN; recovery disabled.\n");}
            else {copy(path,KERNEL_STARTUP_PATH,capacity);print("Invalid KERNEL.INI startup; using EZBOOT.\n");}
            continue;
        }
        for(usize i=0;i<n;i++)path[i]=first[i];
        path[n]=0;
    }
}
static void recovery_boot(void* context,const struct KernelBootOps* ops,const struct BootConfig* config){
    if(!config->recovery[0]){ops->print("RECOVERY_BIN is not configured.\n");ops->failure(context);return;}
    if(fat32_required_missing_mask()&FAT32_REQUIRED_SYS){
        ops->print("Recovery unavailable: SDOS_SYS disk access is blocked after an I/O failure.\n");
        ops->print("Cannot read RECOVERY_BIN; this does not mean the file is missing.\n");
        ops->failure(context);return;
    }
    /* No disk-backed users, ACL setup, OOBE, or services in this path. The
       opt-in physical-console session must never provision replacement users. */
    if(users_enter_recovery()){ops->print("Cannot establish recovery identity.\n");ops->failure(context);return;}
    usize volume;const char* inner;
    if(fat32_path_volume(config->recovery,&volume,&inner)||volume||!fat32_is_file(config->recovery)){
        ops->print("RECOVERY_BIN is missing or unreadable on SDOS_SYS.\n");ops->failure(context);return;
    }
    ops->print("RECOVERY MODE: privileged local console; normal login and services are disabled.\n");
    ops->print("DATA and home directories are unavailable. Accounts were NOT reset.\n");
    storage_init(ops->print);
    ops->print("Loading recovery ");ops->print(config->recovery);ops->print(" from SDOS_SYS...\n");
    if(ops->start_scheduler)ops->start_scheduler(context);
    (void)ops->run(config->recovery,"--recovery");
    ops->print("Recovery application exited. Reboot to retry normal startup.\n");
    ops->failure(context);
}
void kernel_boot(void* context,const struct KernelBootOps* ops) {
    if(ops->prepare(context)||!fat32_init()) {
        ops->print("FAT32 init failed in kernel EXT.\n");ops->failure(context);return;
    }
    if(kernel_api_start_disk_cache)kernel_api_start_disk_cache();
    /* Without it the text console still works. */
    if(kernel_module_load)(void)kernel_module_load("DESKTOP",ops->print);
    struct BootConfig config;boot_config(&config,ops->print);
    ops->devices_ready(context);
    if((sdfs_module_prepare&&sdfs_module_prepare(ops->print))||
       (sdfs_mount_boot&&sdfs_mount_boot(ops->print))){
        ops->print("Experimental data filesystem unavailable; normal startup stopped.\n");
        recovery_boot(context,ops,&config);return;
    }
    storage_init(ops->print);
    if(volume_init()){
        data_io_error(ops->print);
        ops->print("Volume setup failed: check SDOS_DATA and SDOS volume metadata.\n");
        recovery_boot(context,ops,&config);return;
    }
    if(users_init()){
        data_io_error(ops->print);
        const char* reason=users_init_error?users_init_error():0;
        ops->print(reason?reason:"User account initialization failed.");ops->print("\n");
        ops->print("Boot stopped; accounts were NOT reset.\n");
        recovery_boot(context,ops,&config);return;
    }
    /* The supervisor must not share root's identity: user-session login must
       never change the identity of the boot/service supervisor. */
    if(task_set_uid(task_current(),0U)){
        ops->print("Unable to establish system startup identity.\n");ops->failure(context);return;
    }
    char path[128];copy(path,config.startup,sizeof(path));
    if(!fat32_is_file(path)) {
        ops->print("Startup application missing; using EZBOOT.\n");
        copy(path,KERNEL_STARTUP_PATH,sizeof(path));
    }
    if(!fat32_is_file(path)){ops->failure(context);return;}
    ops->print("Loading ");ops->print(path);ops->print(" from FAT32...\n");
    if(ops->start_scheduler)ops->start_scheduler(context);
    if(remote_dbg_start)remote_dbg_start();
    /* The variables that the scripts in /SDOS/env set, before the first program looks for them. */
    if(fat32_is_file(KERNEL_ENV_PATH))(void)ops->run(KERNEL_ENV_PATH,"BOOT");
    for(;;) {
        int status=ops->run(path,"");
        if(status||!ops->restart_terminal){ops->failure(context);return;}
        ops->print("Startup application returned. Restarting EZBOOT.\n");
        copy(path,KERNEL_STARTUP_PATH,sizeof(path));
    }
}
