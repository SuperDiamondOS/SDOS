#include "secure_mount.h"
#include "encrypted_io.h"
#include "secure_random.h"
#include "kernel_api.h"
#include "users.h"
#include "storage_crypto.h"
#include "storage_api.h"
#include "../encryption/provider.h"

static struct SdfsEncrypted* active;
static int default_key;
static struct Sdfs* active_fs;
static void (*backend_read_only)(void*,int);
static void* backend_context;
static char registered_path[128];
static int physical_flush,frozen,failed,finished,validated,weak_flush;
static int last_result;
static struct SdfsEncryptedInfo cached_info;
/* Non-secret boot progress for diagnostics: 1=KDF, 2=password input, 3=open. */
volatile unsigned sdfs_unlock_stage;
static const char factory_password[]="KRNL_DEFAULTPASS";
extern char kernel_api_read_char(void) __attribute__((weak));
static int equal(const char* a,const char* b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static int read_password(char* out,sdfs_size cap,void (*print)(const char*)){
    sdfs_size n=0,overflow=0;
    if(!kernel_api_read_char)return SDFS_UNSUPPORTED;
    for(;;){
        unsigned char c=(unsigned char)kernel_api_read_char();
        if(c==27){sdfs_crypto_wipe(out,cap);return SDFS_CANCELLED;}
        if(c=='\r'||c=='\n'){
            print("\n");
            if(overflow){sdfs_crypto_wipe(out,cap);return SDFS_RANGE;}
            out[n]=0;return (int)n;
        }
        if(c==8||c==127){if(overflow)overflow--;else if(n)n--;continue;}
        if(c>=32&&c<127){if(n+1<cap)out[n++]=(char)c;else overflow++;}
    }
}
int sdfs_secure_prepare(const struct SdfsIo* physical,struct SdfsIo* logical,void** state,
                         void (*print)(const char*)){
    if(!physical||!logical||!state)return SDFS_INVALID;
    struct SdfsEncryptedInfo info;*state=0;*logical=*physical;sdfs_unlock_stage=0;
    if(active)return SDFS_BUSY;
    int rc=sdfs_encrypted_probe(physical,&info);
    if(rc==SDFS_NOT_FOUND)return 0;
    if(rc)return rc;
    /* No writes are made by probe/open. A fresh hardware sample is required
       before admitting a writable encrypted data mount. */
    unsigned char sample[32];rc=sdfs_secure_random(0,sample,sizeof(sample));
    sdfs_crypto_wipe(sample,sizeof(sample));
    if(rc){if(print)print("SDFS: secure hardware randomness unavailable; encrypted writes disabled.\n");return SDFS_ENTROPY;}
    struct SdfsEncryptedHooks hooks={sdfs_secure_random,0,0,0};
    struct SdfsEncrypted* enc=0;
    if(print)print("SDFS: unlocking encrypted SDOS_DATA...\n");
    sdfs_unlock_stage=1;
    rc=sdfs_encrypted_open(physical,factory_password,sizeof(factory_password)-1,&hooks,&enc);
    int provisioned=rc==0;
    while(rc==SDFS_LOCKED&&print&&kernel_api_read_char){
        char password[128];print("SDOS_DATA unlock password (hidden; Esc cancels): ");
        sdfs_unlock_stage=2;
        int n=read_password(password,sizeof(password),print);
        if(n<0){sdfs_crypto_wipe(password,sizeof(password));return n;}
        if(n<8||n>127){sdfs_crypto_wipe(password,sizeof(password));print("Password must contain 8..127 printable characters.\n");continue;}
        print("Unlocking...\n");
        sdfs_unlock_stage=1;
        rc=sdfs_encrypted_open(physical,password,(sdfs_size)n,&hooks,&enc);
        sdfs_crypto_wipe(password,sizeof(password));
        if(rc==SDFS_LOCKED)print("Incorrect password or damaged encryption header. Try again.\n");
    }
    if(rc)return rc;
    rc=sdfs_encrypted_get_info(enc,&info);
    if(rc||!equal(info.label,"SDOS_DATA")){sdfs_encrypted_close(enc);return rc?rc:SDFS_INVALID;}
    *state=enc;*logical=*sdfs_encrypted_io(enc);active=enc;default_key=provisioned;sdfs_unlock_stage=3;
    physical_flush=!!physical->flush;frozen=failed=finished=validated=weak_flush=0;last_result=0;
    cached_info=info;
    return 0;
}
int sdfs_secure_flush(void* p,int enabled){
    int rc=sdfs_encrypted_set_flush(p,enabled);
    if(!rc&&p==active)(void)sdfs_encrypted_get_info(p,&cached_info);
    return rc;
}
void sdfs_secure_weak_flush(void* p){if(p&&p==active)weak_flush=1;}
int sdfs_secure_identity(void* p,const struct SdfsInfo* fs){
    if(!p)return 0;
    if(p==active)validated=0;
    if(!fs)return SDFS_INVALID;
    struct SdfsEncryptedInfo info;int rc=sdfs_encrypted_get_info(p,&info);if(rc)return rc;
    for(unsigned i=0;i<16;i++)if(info.uuid[i]!=fs->uuid[i])return SDFS_CORRUPT;
    if(!equal(info.label,fs->label))return SDFS_CORRUPT;
    if(p==active)validated=1;
    return 0;
}
static int storage_result(int rc){
    if(!rc)return STORAGE_OK;
    if(rc==SDFS_REKEY_UNCERTAIN)return STORAGE_DATA_REKEY_UNCERTAIN;
    if(rc==SDFS_READ_ONLY)return STORAGE_MEDIA_READ_ONLY;
    if(rc==SDFS_BUSY)return STORAGE_BUSY;
    if(rc==SDFS_UNSUPPORTED)return STORAGE_UNSUPPORTED;
    if(rc==SDFS_INVALID||rc==SDFS_RANGE)return STORAGE_INVALID;
    return STORAGE_IO;
}
static void print_percent(void (*print)(const char*),unsigned n){
    char text[8];unsigned at=0;
    if(n>=100)text[at++]='1';
    if(n>=10)text[at++]=(char)('0'+(n/10)%10);
    text[at++]=(char)('0'+n%10);text[at++]='%';text[at++]='\n';text[at]=0;
    if(print){print("SDFS: resuming data-key reset ");print(text);}
}
static unsigned reset_percent(sdfs_u64 completed,sdfs_u64 total){
    if(!total)return 0;
    if(completed>=total)return 100;
    /* Keep this diagnostic free of 64-bit division helpers on 32-bit kernels. */
    while(total>0xffffffffU/100U){total>>=1;completed>>=1;}
    unsigned percent=(unsigned)completed*100U/(unsigned)total;
    return percent<100?percent:99;
}
int sdfs_secure_recover(void* p,struct SdfsIo* logical,void (*print)(const char*)){
    if(!p)return SDFS_OK;
    if(p!=active||!validated||!logical)return SDFS_INVALID;
    int rc=sdfs_encrypted_recover(p);if(rc)return rc;
    struct SdfsEncryptedProgress progress;
    unsigned previous=101;
    for(;;){
        rc=sdfs_encrypted_get_progress(p,&progress);if(rc)return rc;
        if(progress.error)return progress.error;
        if(progress.state==SDFS_RESET_IDLE){
            if(previous!=101)print_percent(print,100);
            *logical=*sdfs_encrypted_io(p);return SDFS_OK;
        }
        if(progress.state!=SDFS_RESET_CONVERT&&progress.state!=SDFS_RESET_FINALIZE)return SDFS_CORRUPT;
        if(!physical_flush)return SDFS_UNSUPPORTED;
        unsigned percent=reset_percent(progress.completed_blocks,progress.total_blocks);
        if(percent!=previous){print_percent(print,percent);previous=percent;}
        /* Boot has no GUI or writable FS yet; each engine call stays bounded. */
        rc=sdfs_encrypted_reset_step(p,4);if(rc)return rc;
    }
}
static int freeze(void){
    /* Gate filesystem entry points, not physical I/O used by sync/reset.
       Kernel API critical context serializes this whole transition. */
    if(backend_read_only)backend_read_only(backend_context,1);
    frozen=1;
    int rc=SDFS_OK;
    if(active_fs){
        struct SdfsInfo info;
        rc=sdfs_info(active_fs,&info);
        if(!rc){
            rc=sdfs_sync(active_fs);
            /* A no-journal engine has no dirty transaction cache. Rotation
               still performs its own mandatory ORIGINAL physical barrier. */
            if(rc==SDFS_UNSUPPORTED&&!(info.features&SDFS_FEATURE_JOURNAL)&&!info.flush_available)rc=0;
        }
    }
    if(!rc&&active_fs)rc=sdfs_set_read_only(active_fs,1);
    return rc;
}
static int writable_engine(void){
    if(!active_fs)return SDFS_OK;
    struct SdfsInfo info;int rc=sdfs_info(active_fs,&info);
    return rc?rc:info.read_only?SDFS_READ_ONLY:SDFS_OK;
}
static int thaw(void){
    int rc=active_fs?sdfs_set_read_only(active_fs,0):SDFS_OK;
    if(!rc){frozen=0;if(backend_read_only)backend_read_only(backend_context,0);}
    return rc;
}
static int poison(int rc){
    failed=1;last_result=storage_result(rc);
    if(backend_read_only)backend_read_only(backend_context,1);
    frozen=1;if(active_fs)(void)sdfs_set_read_only(active_fs,1);
    return last_result;
}
static int snapshot(void* p,struct StorageEncryptionRequest* r){
    struct SdfsEncryptedInfo info;struct SdfsEncryptedProgress progress;
    int rc=sdfs_encrypted_get_progress(p,&progress);
    if(rc&&!failed)return storage_result(rc);
    if(rc)progress=(struct SdfsEncryptedProgress){0};
    rc=sdfs_encrypted_get_info(p,&info);
    if(rc){
        if(!failed&&!progress.error)return storage_result(rc);
        info=cached_info;
    }else cached_info=info;
    int engine_read_only=0;
    if(active_fs){
        struct SdfsInfo fs_info;
        engine_read_only=sdfs_info(active_fs,&fs_info)!=SDFS_OK||fs_info.read_only;
    }
    r->flags=STORAGE_CRYPTO_ENCRYPTED|(default_key?STORAGE_CRYPTO_DEFAULT_KEY:0)|
        ((weak_flush||(info.flags&SDFS_ENCRYPTED_INFO_NO_FLUSH))?STORAGE_CRYPTO_WEAK_DURABILITY:0)|
        ((engine_read_only||frozen||failed||progress.error||(info.flags&SDFS_ENCRYPTED_INFO_READ_ONLY))?STORAGE_CRYPTO_READ_ONLY:0);
    if(physical_flush&&!(r->flags&STORAGE_CRYPTO_READ_ONLY)&&(info.flags&SDFS_ENCRYPTED_INFO_CAN_RESET))r->flags|=STORAGE_CRYPTO_CAN_RESET;
    if(!failed&&!progress.error&&(progress.state==SDFS_RESET_CONVERT||progress.state==SDFS_RESET_FINALIZE))r->flags|=STORAGE_CRYPTO_RESUMABLE;
    r->state=failed||progress.error?STORAGE_CRYPTO_ERROR:progress.state==SDFS_RESET_CONVERT?STORAGE_CRYPTO_CONVERT:
        progress.state==SDFS_RESET_FINALIZE?STORAGE_CRYPTO_FINALIZE:finished?STORAGE_CRYPTO_DONE:STORAGE_CRYPTO_IDLE;
    r->completed=progress.completed_blocks;r->total=progress.total_blocks;r->generation=progress.key_epoch;
    r->result=failed?last_result:storage_result(progress.error);
    return STORAGE_OK;
}
static int reset_dak(void* p,const unsigned char* password,unsigned length){
    if(failed)return last_result;
    if(frozen)return STORAGE_BUSY;
    if(!active_fs||p!=active||!validated)return STORAGE_UNSUPPORTED;
    if(!physical_flush)return STORAGE_UNSUPPORTED;
    if(!storage_crypto_password_valid(password,length))return STORAGE_INVALID;
    int rc=writable_engine();if(rc)return storage_result(rc);
    struct SdfsEncryptedInfo info;rc=sdfs_encrypted_get_info(p,&info);if(rc)return storage_result(rc);
    if(info.flags&SDFS_ENCRYPTED_INFO_READ_ONLY)return STORAGE_MEDIA_READ_ONLY;
    if(!(info.flags&SDFS_ENCRYPTED_INFO_CAN_RESET))return STORAGE_UNSUPPORTED;
    rc=freeze();if(rc)return poison(rc);
    rc=sdfs_encrypted_reset_dak(p,password,length,0);if(rc)return poison(rc);
    default_key=0;finished=0;return STORAGE_OK;
}
static int reset_step(void* p,unsigned budget){
    if(failed)return last_result;
    if(!frozen)return finished?STORAGE_OK:STORAGE_INVALID;
    int rc=sdfs_encrypted_reset_step(p,budget);if(rc)return poison(rc);
    struct SdfsEncryptedProgress progress;rc=sdfs_encrypted_get_progress(p,&progress);
    if(rc||progress.error)return poison(rc?rc:progress.error);
    if(progress.state==SDFS_RESET_IDLE){
        rc=thaw();if(rc)return poison(rc);
        finished=1;
    }
    return STORAGE_OK;
}
static const struct StorageEncryptionProvider provider={snapshot,reset_dak,reset_step};
int sdfs_secure_bind(void* p,struct Sdfs* fs,const char* path,void (*read_only)(void*,int),void* context){
    if(!p||p!=active||!fs||!validated||registered_path[0])return STORAGE_INVALID;
    int rc=storage_crypto_register(path,"SDFS",&provider,p);if(rc)return rc;
    unsigned i=0;do{registered_path[i]=path[i];}while(path[i++]);
    active_fs=fs;backend_read_only=read_only;backend_context=context;return STORAGE_OK;
}
void sdfs_secure_close(void* p){
    if(active==p){
        if(registered_path[0]&&storage_crypto_unregister(registered_path,p)==STORAGE_BUSY)return;
        registered_path[0]=0;active=0;active_fs=0;backend_read_only=0;backend_context=0;default_key=0;
    }
    sdfs_encrypted_close(p);
}
int sdfs_data_security(unsigned operation,void* data,sdfs_size size){
    if(!data||size!=sizeof(struct StorageDataSecurity))return STORAGE_INVALID;
    struct StorageDataSecurity* r=data;
    if(r->size!=sizeof(*r))return STORAGE_INVALID;
    r->flags=0;
    if(!active)return operation==STORAGE_DATA_SECURITY?STORAGE_OK:STORAGE_UNSUPPORTED;
    struct SdfsEncryptedInfo info;int rc=sdfs_encrypted_get_info(active,&info);
    if(rc)return STORAGE_IO;
    r->flags=STORAGE_DATA_ENCRYPTED|(default_key?STORAGE_DATA_DEFAULT_KEY:0)|
        ((weak_flush||(info.flags&SDFS_ENCRYPTED_INFO_NO_FLUSH))?STORAGE_DATA_WEAK_DURABILITY:0);
    if(operation==STORAGE_DATA_SECURITY)return STORAGE_OK;
    if(operation!=STORAGE_DATA_REKEY)return STORAGE_UNSUPPORTED;
    u32 uid=0,groups=0;
    if(!users_identity(&uid,&groups)||!(groups&1U))return STORAGE_DENIED;
    if(!storage_crypto_password_valid(r->password,r->password_length))return STORAGE_INVALID;
    if(failed)return last_result;
    if(frozen)return STORAGE_BUSY;
    rc=writable_engine();if(rc)return storage_result(rc);
    rc=freeze();if(rc)return poison(rc);
    rc=sdfs_encrypted_rekey(active,r->password,r->password_length,0);
    if(rc)return poison(rc);
    rc=thaw();if(rc)return poison(rc);
    default_key=0;r->flags&=~STORAGE_DATA_DEFAULT_KEY;return STORAGE_OK;
}
