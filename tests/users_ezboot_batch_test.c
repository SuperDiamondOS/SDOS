#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/kernel/core/users/users.c"

/* Fast deterministic hashing here makes exhaustive failure injection practical.
   The companion legacy tests run the actual PBKDF2 implementation. */
static struct TestFile {char path[1024],data[DB_SIZE];usize size;int dir;} files[512];
static int current,depth,modern,watch,mutations,fail_at,partial,allocations,fail_alloc;
static int outstanding,hashes,db_writes,fail_scan,alias_mode,read_fail,protect_calls;
static int retain_home,mutate_request;
static u32 identity,read_errors;
static struct UserSetupBatch* caller_request;
static struct Database before;
static char disk_before[DB_SIZE];
static usize disk_before_size;
struct Allocation {usize size;max_align_t alignment;};

static int file_index(const char* p){for(int i=0;i<512;i++)if(*files[i].path&&!strcmp(files[i].path,p))return i;return -1;}
static int new_file(const char* p){int i=file_index(p);if(i>=0)return i;for(i=0;i<512&&*files[i].path;i++){}assert(i<512);memset(&files[i],0,sizeof(files[i]));strcpy(files[i].path,p);return i;}
static int fault(void){return watch&&++mutations==fail_at;}
static int metadata(const char* p){return !strncmp(p,"/__sdos_vol__",13)||!strncmp(p,"/sdos_vol",9);}
static void policy_path(char* out,const char* path,u32 uid){
    if(modern)snprintf(out,1024,"/__sdos_vol__/perms%s/.json",path);
    else snprintf(out,1024,"/sdos_vol/perms/user-%u.json",uid);
}
u32 fat32_read_errors(void){return read_errors;}
int task_current(void){return current;}
u32 task_uid(int id){(void)id;return identity;}
int task_capacity(void){return 1;}
int task_live(int id){return id==0;}
int task_parent(int id){(void)id;return -1;}
int task_set_uid(int id,u32 uid){(void)id;identity=uid;return 0;}
u32 task_ticks(void){return 1234;}
void task_fs_internal(int change){depth+=change;assert(depth>=0);}
int task_fs_is_internal(void){return depth!=0;}
int users_task_for_pid(int pid){return pid==0?0:-1;}
void task_yield(void){
    if(!watch)return;
    assert(depth==0 && !memcmp(&db,&before,sizeof(db)));
    struct UserRequest request={.index=2};struct UserInfo out;
    assert(users_control(USER_LIST,&request,&out,sizeof(out))==USER_NOT_FOUND);
    assert(users_control(USER_SETUP_BATCH,(const struct UserRequest*)caller_request,0,0)==USER_BUSY);
    if(mutate_request){caller_request->count=1;strcpy(caller_request->accounts[1].username,"tampered");mutate_request=0;}
}
void* kernel_api_mem_alloc(usize n){
    if(watch&&++allocations==fail_alloc)return NULL;
    struct Allocation* a=calloc(1,sizeof(*a)+n);assert(a);a->size=n;outstanding++;return a+1;
}
void kernel_api_mem_free(void* p){
    if(!p)return;struct Allocation* a=(struct Allocation*)p-1;
    if(watch)for(usize i=0;i<a->size;i++)assert(!((u8*)p)[i]);
    outstanding--;free(a);
}
void password_derive(const char* password,const u8 salt[16],u32 rounds,u8 out[32]){
    assert(rounds==ROUNDS);hashes++;
    u32 h=2166136261U;for(const char* p=password;*p;p++)h=(h^(u8)*p)*16777619U;
    for(int i=0;i<32;i++)out[i]=(u8)(h>>(8*(i%4)))^salt[i%16]^(u8)i;
    password_progress();
}
int fat32_is_dir(const char* p){
    if(read_fail&&!strcmp(p,"/home/user1")){read_errors++;read_fail=0;return 0;}
    if(metadata(p)&&!depth)return 0;
    if(!strcmp(p,"/"))return 1;int i=file_index(p);return i>=0&&files[i].dir;
}
int fat32_is_file(const char* p){if(metadata(p)&&!depth)return 0;int i=file_index(p);return i>=0&&!files[i].dir;}
int fat32_mkdir(const char* p){
    int fail=fault();if(fail&&!partial)return -1;
    if(file_index(p)>=0)return -1;
    char parent[1024];strcpy(parent,p);char* slash=strrchr(parent,'/');assert(slash);
    if(slash==parent)slash[1]=0;else *slash=0;
    if(!fat32_is_dir(parent))return -1;
    files[new_file(p)].dir=1;return fail?-1:0;
}
int fat32_rmdir(const char* p){
    int i=file_index(p);if(i<0||!files[i].dir)return -1;
    if(retain_home&&!strcmp(p,"/home/user0/desktop")){
        int k=new_file("/home/user0/desktop/keep.txt");strcpy(files[k].data,"do not delete");files[k].size=13;retain_home=0;
    }
    for(int k=0;k<512;k++)if(k!=i&&*files[k].path&&prefix(files[k].path,p))return -1;
    files[i].path[0]=0;return 0;
}
int fat32_write_file(const char* p,const void* data,usize n){
    if(watch&&!strcmp(p,DB_TEMP))db_writes++;
    int fail=fault();if(fail&&!partial)return -1;
    int i=new_file(p);assert(n<DB_SIZE);memcpy(files[i].data,data,n);files[i].data[n]=0;files[i].size=n;return fail?-1:0;
}
int fat32_read_file(const char* p,void* out,usize cap,usize* n){int i=file_index(p);if(i<0||files[i].dir||files[i].size>cap)return -1;*n=files[i].size;memcpy(out,files[i].data,*n);return 0;}
int fat32_get_file_size(const char* p,usize* n){int i=file_index(p);if(i<0)return -1;*n=files[i].size;return 0;}
int fat32_delete_file(const char* p){int fail=fault();if(fail&&!partial)return -1;int i=file_index(p);if(i<0||files[i].dir)return -1;files[i].path[0]=0;return fail?-1:0;}
int fat32_rename(const char* p,const char* q){int fail=fault();if(fail&&!partial)return -1;int i=file_index(p);if(i<0||file_index(q)>=0)return -1;strcpy(files[i].path,q);return fail?-1:0;}
int fat32_path_volume(const char* p,usize* index,const char** inner){*index=0;*inner=p;return 0;}
int fat32_path_readonly(const char* path){(void)path;return 0;}
int fs_dispatch_access(const char* path,u32 uid,u32 groups,int write){(void)path;(void)uid;(void)groups;(void)write;return 1;}
int fat32_get_mount_info(usize index,struct FsMountInfo* out){if(index)return 0;memset(out,0,sizeof(*out));strcpy(out->mount_path,"/");return 1;}
int volume_virtual_permissions(void){return 1;}
int volume_resolve_system(const char* path,char* out,usize cap){return volume_resolve(path,out,cap,1);}
int volume_group_right(const char* path,u32 groups,int write){(void)path;(void)groups;(void)write;return 0;}
int volume_ring0(const char* path,u32 uid,u32 groups){(void)path;(void)uid;(void)groups;return 1;}
int volume_device_right(u32 bit,u32 uid,u32 groups){(void)bit;(void)uid;(void)groups;return 1;}
int fs_dispatch_path(const char* path){(void)path;return 0;}
int volume_rule_get(struct UserPermissionRequest* r){(void)r;return USER_NOT_FOUND;}
int volume_rule_set(const struct UserPermissionRequest* r){(void)r;return USER_IO_ERROR;}
int volume_is_metadata(const char* p){return metadata(p);}
void volume_note_write(const char* p){(void)p;}
int volume_check(const char* p,u32 uid,u32 groups,int write){(void)p;(void)uid;(void)groups;(void)write;return 0;}
int volume_resolve(const char* p,char* out,usize cap,int follow){
    if(alias_mode&&!strncmp(p,"/home/user",10)){
        if(alias_mode==1)p="/home/root/private";
        else if(alias_mode==2)p="/home/shared";
        else if(follow)p="/home/link-target";
    }
    if(strlen(p)>=cap)return -1;strcpy(out,p);return 0;
}
int volume_init(void){
    char path[1024];const char* root=modern?"/__sdos_vol__":"/sdos_vol";
    users_fs_internal(1);
    if(!fat32_is_dir(root))assert(!fat32_mkdir(root));
    snprintf(path,sizeof(path),"%s/perms",root);if(!fat32_is_dir(path))assert(!fat32_mkdir(path));
    users_fs_internal(-1);return 0;
}
int volume_protect_home_path(const char* p,u32 uid){
    char policy[1024],text[1100];policy_path(policy,p,uid);protect_calls++;
    users_fs_internal(1);
    int i=file_index(policy);if(i>=0){int ok=(u32)strtoul(files[i].data,0,10)==uid;users_fs_internal(-1);return ok?0:-1;}
    for(usize k=1;policy[k];k++)if(policy[k]=='/'){
        policy[k]=0;int rc=fat32_is_dir(policy)?0:fat32_mkdir(policy);policy[k]='/';if(rc){users_fs_internal(-1);return -1;}
    }
    snprintf(text,sizeof(text),"%u:%s",uid,p);int rc=fat32_write_file(policy,text,strlen(text));users_fs_internal(-1);return rc;
}
int volume_protect_home(const char* p,u32 uid){char path[64];snprintf(path,sizeof(path),"/home/%s",p);return volume_protect_home_path(path,uid);}
int volume_next_uid(u32 first,u32* out){
    if(fail_scan)return -1;
    while(first<0xffffffffU){int reserved=0;for(int i=0;i<512;i++)if(metadata(files[i].path)&&!files[i].dir&&*files[i].path&&(u32)strtoul(files[i].data,0,10)==first)reserved=1;
        if(!reserved){*out=first;return 0;}first++;
    }return -1;
}
static struct UserSetupBatch* reset(int layout,unsigned count){
    assert(!outstanding);watch=0;modern=layout;memset(files,0,sizeof(files));memset(&db,0,sizeof(db));
    ready=busy=storage_ready=depth=current=0;identity=0;read_errors=0;
    fail_at=partial=fail_alloc=fail_scan=alias_mode=read_fail=retain_home=mutate_request=0;
    assert(!users_init());before=db;outstanding=0; /* the database itself keeps its memory */
    int i=file_index(DB_PATH);assert(i>=0);disk_before_size=files[i].size;memcpy(disk_before,files[i].data,disk_before_size);
    struct UserSetupBatch* r=calloc(1,sizeof(*r));assert(r);r->size=sizeof(*r);r->count=count;strcpy(r->root_password,"root secret");
    for(unsigned k=0;k<count&&k<USER_SETUP_MAX_ACCOUNTS;k++){snprintf(r->accounts[k].username,32,"user%u",k);strcpy(r->accounts[k].password,"account secret");}
    caller_request=r;watch=1;mutations=allocations=hashes=db_writes=protect_calls=0;return r;
}
static int call(struct UserSetupBatch* r){int rc=users_control(USER_SETUP_BATCH,(const struct UserRequest*)r,0,0);assert(!busy&&!depth&&!outstanding);return rc;}
static void unchanged(void){
    assert(!memcmp(&db,&before,sizeof(db)));int i=file_index(DB_PATH);assert(i>=0&&files[i].size==disk_before_size&&!memcmp(files[i].data,disk_before,disk_before_size));
    assert(db.users[named("root")].locked);
}
static void no_new_paths(void){for(int i=0;i<512;i++)if(*files[i].path)assert(!strstr(files[i].path,"/user0")&&!strstr(files[i].path,"/user1")&&!strstr(files[i].path,"user-2.json")&&!strstr(files[i].path,"user-3.json"));}
static void release_request(struct UserSetupBatch* r){memset(r,0,sizeof(*r));free(r);watch=0;}
static void invalid_requests(void){
    for(int test=0;test<15;test++){
        struct UserSetupBatch* r=reset(1,2);int expected=USER_INVALID;
        if(test==0)r->size--;
        if(test==1)r->count=0;
        if(test==2)r->count=17;
        if(test==3)r->root_password[0]=0;
        if(test==4)memset(r->root_password,'x',128);
        if(test==5)r->accounts[1].password[0]=0;
        if(test==6)memset(r->accounts[1].password,'x',128);
        if(test==7)strcpy(r->accounts[1].username,"root");
        if(test==8)strcpy(r->accounts[1].username,"_reserved");
        if(test==9)strcpy(r->accounts[1].username,"../bad");
        if(test==10)memset(r->accounts[1].username,'x',32);
        if(test==11){strcpy(r->accounts[1].username,r->accounts[0].username);expected=USER_EXISTS;}
        if(test==12){identity=99;expected=USER_DENIED;}
        if(test==13){db.sequence=0xfffffffeU;before=db;expected=USER_LIMIT;}
        if(test==14){db.next_uid=0xffffffffU;before=db;expected=USER_IO_ERROR;}
        assert(call(r)==expected);assert(!mutations&&!hashes);unchanged();release_request(r);
    }
}
int main(void){
    _Static_assert(USER_SETUP_BATCH==16&&USER_SETUP_MAX_ACCOUNTS==16,"batch ABI op/capacity");
    _Static_assert(sizeof(struct UserSetupAccount)==160&&sizeof(struct UserSetupBatch)==2696,"batch ABI layout");
    invalid_requests();
    for(int mode=1;mode<=3;mode++){
        struct UserSetupBatch* r=reset(1,2);alias_mode=mode;
        assert(call(r)<0);assert(!mutations&&!hashes);unchanged();release_request(r);
    }
    for(int layout=0;layout<2;layout++){
        struct UserSetupBatch* r=reset(layout,2);mutate_request=1;
        assert(!call(r));assert(db_writes==1&&hashes==3&&protect_calls==2);
        assert(named("user0")>=0&&named("user1")>=0&&named("tampered")<0&&!db.users[named("root")].locked);
        assert(db.users[named("user0")].groups==(1U<<group("canlogin")));
        assert(memcmp(db.users[named("user0")].hash,db.users[named("user1")].hash,32));
        assert(!strstr(files[file_index(DB_PATH)].data,"account secret"));
        int steps=mutations,allocation_count=allocations;assert(call(r)==USER_DENIED);release_request(r);
        for(int after=0;after<2;after++)for(int step=1;step<=steps;step++){
            r=reset(layout,2);fail_at=step;partial=after;
            assert(call(r)==USER_IO_ERROR);unchanged();no_new_paths();
            assert(file_index(DB_TEMP)<0);fail_at=0;partial=0;
            assert(!call(r));assert(named("user1")>=0);release_request(r);
        }
        for(int allocation=1;allocation<=allocation_count;allocation++){
            r=reset(layout,2);fail_alloc=allocation;
            int rc=call(r);assert(rc==USER_LIMIT||rc==USER_IO_ERROR);unchanged();no_new_paths();release_request(r);
        }
        r=reset(layout,16);assert(!call(r));assert(hashes==17&&db_writes==1&&db.next_uid==18);
        for(int i=0;i<16;i++){char name[32];snprintf(name,sizeof(name),"user%d",i);assert(named(name)>=0);}
        watch=0;ready=0;assert(!users_init());assert(named("user15")>=0);release_request(r);
    }
    struct UserSetupBatch* r=reset(1,2);read_fail=1;assert(call(r)==USER_IO_ERROR);assert(!mutations&&!hashes);unchanged();release_request(r);
    r=reset(1,2);fail_scan=1;assert(call(r)==USER_IO_ERROR);assert(!mutations&&!hashes);unchanged();release_request(r);
    r=reset(1,2);watch=0;assert(!fat32_mkdir("/home/user1"));watch=1;mutations=0;
    assert(call(r)==USER_EXISTS);assert(!mutations&&!hashes&&fat32_is_dir("/home/user1"));unchanged();release_request(r);
    r=reset(1,2);for(int i=2;i<ACCOUNT_MAX;i++){snprintf(db.users[i].name,32,"existing%d",i);db.users[i].uid=(u32)i;}
    before=db;assert(call(r)==USER_LIMIT);assert(!mutations&&!hashes);unchanged();release_request(r);
    /* Cleanup may not remove concurrent data, nor discard its ownership ACL. */
    r=reset(1,2);assert(!call(r));int temp_step=mutations-2;release_request(r);
    r=reset(1,2);fail_at=temp_step;retain_home=1;assert(call(r)==USER_IO_ERROR);unchanged();
    assert(file_index("/home/user0/desktop/keep.txt")>=0);
    assert(file_index("/__sdos_vol__/perms/home/user0/.json")>=0);
    assert(file_index("/__sdos_vol__/perms/home/user1/.json")<0);
    u32 next;assert(!volume_next_uid(2,&next)&&next==3);release_request(r);
    puts("PASS batch OOBE: ABI, 1..16 accounts, preflight, snapshots, single DB commit, legacy/modern ACL rollback, partial I/O, OOM, retries, retained-data protection, password wiping");
    return 0;
}
