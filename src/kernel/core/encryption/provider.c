#include "provider.h"
#include "storage_api.h"
#include "users.h"

#define PROVIDERS 64U
struct Registration {
    char path[128],name[32];
    const struct StorageEncryptionProvider* ops;
    void* context;
};
static struct Registration registry[PROVIDERS];
static volatile int busy;
static unsigned length(const char* s,unsigned cap){unsigned n=0;if(!s)return cap;while(n<cap&&s[n])n++;return n;}
static char lower(char c){return c>='A'&&c<='Z'?(char)(c+32):c;}
static int equal(const char* a,const char* b){while(*a&&lower(*a)==lower(*b)){a++;b++;}return lower(*a)==lower(*b);}
static void copy(char* d,const char* s){while((*d++=*s++)){} }
static int valid_path(const char* p){
    unsigned n=length(p,128);if(!n||n==128||p[0]!='/')return 0;
    if(n>1&&p[n-1]=='/')return 0;
    for(unsigned i=1;i<n;i++){
        if((unsigned char)p[i]<32||(unsigned char)p[i]>=127||p[i]=='\\'||(p[i]=='/'&&p[i-1]=='/'))return 0;
        if(p[i]=='.'&&p[i-1]=='/'&&(!p[i+1]||p[i+1]=='/'||(p[i+1]=='.'&&(!p[i+2]||p[i+2]=='/'))))return 0;
    }
    return 1;
}
int storage_crypto_password_valid(const unsigned char* p,unsigned n){
    static const char factory[]="KRNL_DEFAULTPASS";
    if(!p||n<8||n>127)return 0;
    unsigned diff=n!=(sizeof(factory)-1);
    for(unsigned i=0;i<n;i++){
        if(p[i]<32||p[i]>126)return 0;
        if(i<sizeof(factory)-1)diff|=p[i]^(unsigned char)factory[i];
    }
    return !!diff;
}
int storage_crypto_register(const char* path,const char* name,const struct StorageEncryptionProvider* ops,void* context){
    if(!valid_path(path)||!length(name,32)||length(name,32)==32||!ops||!ops->snapshot)return STORAGE_INVALID;
    if(__sync_lock_test_and_set(&busy,1))return STORAGE_BUSY;
    int rc=STORAGE_LIMIT;struct Registration* free_slot=0;
    for(unsigned i=0;i<PROVIDERS;i++){
        if(!registry[i].ops){if(!free_slot)free_slot=&registry[i];}
        else if(equal(path,registry[i].path)){rc=STORAGE_EXISTS;goto done;}
    }
    if(free_slot){copy(free_slot->path,path);copy(free_slot->name,name);free_slot->context=context;free_slot->ops=ops;rc=STORAGE_OK;}
done:
    __sync_lock_release(&busy);return rc;
}
int storage_crypto_unregister(const char* path,void* context){
    if(!valid_path(path))return STORAGE_INVALID;
    if(__sync_lock_test_and_set(&busy,1))return STORAGE_BUSY;
    int rc=STORAGE_END;
    for(unsigned i=0;i<PROVIDERS;i++)if(registry[i].ops&&equal(path,registry[i].path)&&registry[i].context==context){
        registry[i]=(struct Registration){0};rc=STORAGE_OK;break;
    }
    __sync_lock_release(&busy);return rc;
}
int storage_crypto_control(unsigned op,void* data,__SIZE_TYPE__ size){
    if(!data||size!=sizeof(struct StorageEncryptionRequest))return STORAGE_INVALID;
    struct StorageEncryptionRequest* r=data;
    r->result=STORAGE_INVALID;
    if(r->size!=sizeof(*r)||r->version!=STORAGE_CRYPTO_VERSION||r->reserved||!valid_path(r->mount_path))return r->result;
    r->flags=r->state=0;r->completed=r->total=r->generation=0;r->provider[0]=0;
    if(op<STORAGE_CRYPTO_INFO||op>STORAGE_CRYPTO_GET_PROGRESS)return r->result=STORAGE_UNSUPPORTED;
    int mutate=op==STORAGE_RESET_DAK||op==STORAGE_CRYPTO_STEP;
    if(mutate){
        u32 uid=0,groups=0;
        if(!users_identity(&uid,&groups)||!(groups&1U))return r->result=STORAGE_DENIED;
        if(op==STORAGE_RESET_DAK&&!storage_crypto_password_valid(r->password,r->password_length))return r->result;
        if(op==STORAGE_CRYPTO_STEP&&(!r->budget||r->budget>STORAGE_CRYPTO_MAX_BUDGET))return r->result;
    }
    if(__sync_lock_test_and_set(&busy,1))return r->result=STORAGE_BUSY;
    int rc=STORAGE_UNSUPPORTED;
    for(unsigned i=0;i<PROVIDERS;i++){
        struct Registration* p=&registry[i];
        if(!p->ops||!equal(p->path,r->mount_path))continue;
        /* Providers see only their context and a fresh output, not passwords
           or user-controlled output fields during snapshot queries. */
        struct StorageEncryptionRequest snapshot={0};
        if(op==STORAGE_RESET_DAK)rc=p->ops->reset_dak?p->ops->reset_dak(p->context,r->password,r->password_length):STORAGE_UNSUPPORTED;
        else if(op==STORAGE_CRYPTO_STEP)rc=p->ops->step?p->ops->step(p->context,r->budget):STORAGE_UNSUPPORTED;
        else rc=STORAGE_OK;
        int query=p->ops->snapshot(p->context,&snapshot);
        if(!rc&&query)rc=query;
        r->flags=snapshot.flags;r->state=snapshot.state;r->completed=snapshot.completed;
        r->total=snapshot.total;r->generation=snapshot.generation;
        r->result=rc?rc:snapshot.result;copy(r->provider,p->name);
        break;
    }
    if(!r->provider[0])r->result=rc;
    __sync_lock_release(&busy);return rc;
}
