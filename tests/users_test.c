#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/kernel/core/users/users.c"
static struct {char path[128];char data[DB_SIZE];usize size;int dir;} files[256];
enum { TEST_TASKS=129 };
static int used,current=1,fail_write;static u32 ids[TEST_TASKS];static int live[TEST_TASKS],internal_depth[TEST_TASKS];
static int fail_database_write,fail_uid_scan,allow_home_change;
static int fail_database_lookup;static u32 io_errors;
static int media_readonly;
int fat32_path_readonly(const char* path){(void)path;return media_readonly;}
int fs_dispatch_access(const char* path,u32 uid,u32 groups,int write){(void)path;(void)uid;(void)groups;(void)write;return 1;}
u32 fat32_read_errors(void){return io_errors;}
int task_capacity(void){return TEST_TASKS;}
void task_fs_internal(int change){internal_depth[current]+=change;}
int task_fs_is_internal(void){return internal_depth[current]!=0;}
int task_current(void){return current;}
void task_yield(void){}
u32 task_uid(int id){return ids[id];}
int task_live(int id){return id>=0&&id<TEST_TASKS&&live[id];}
int task_set_uid(int id,u32 uid){ids[id]=uid;return 0;}
int task_parent(int id){return id==2?1:0;}
u32 task_ticks(void){return 100;}
int users_task_for_pid(int pid){return task_live(pid)?pid:-1;}
void* kernel_api_mem_alloc(usize n){return calloc(1,n);}
void kernel_api_mem_free(void* p){free(p);}
int volume_init(void){return 0;}
int volume_protect_home(const char* name,u32 uid){
    char path[80],stored[128];usize n=0;snprintf(path,sizeof(path),"/sdos_vol/perms/user-%u.json",uid);
    if(fat32_is_file(path)&&!allow_home_change)return fat32_read_file(path,stored,sizeof(stored),&n)||n!=strlen(name)||memcmp(stored,name,n)?-1:0;
    return fat32_write_file(path,name,strlen(name));
}
int volume_protect_home_path(const char* path,u32 uid){
    return volume_protect_home(!strncmp(path,"/home/",6)?path+6:path,uid);
}
int volume_next_uid(u32 first,u32* out){
    if(fail_uid_scan||!out)return -1;
    for(;first<0xffffffffU;first++){
        char path[80];snprintf(path,sizeof(path),"/sdos_vol/perms/user-%u.json",first);
        if(!fat32_is_file(path)&&!fat32_is_dir(path)){*out=first;return 0;}
    }
    return -1;
}
int volume_virtual_permissions(void){return 1;}
int volume_resolve_system(const char* path,char* out,usize cap){return volume_resolve(path,out,cap,1);}
int volume_group_right(const char* path,u32 groups,int write){(void)path;(void)groups;(void)write;return 0;}
int volume_ring0(const char* path,u32 uid,u32 groups){(void)path;(void)uid;(void)groups;return 1;}
int volume_device_right(u32 bit,u32 uid,u32 groups){(void)bit;(void)uid;(void)groups;return 1;}
int fs_dispatch_path(const char* path){(void)path;return 0;}
int volume_rule_get(struct UserPermissionRequest* r){(void)r;return USER_NOT_FOUND;}
int volume_rule_set(const struct UserPermissionRequest* r){(void)r;return USER_IO_ERROR;}
int volume_is_metadata(const char* path){return !strncmp(path,"/__sdos_vol__",13)||!strncmp(path,"/sdos_vol",9);}
void volume_note_write(const char* path){(void)path;}
int volume_resolve(const char* path,char* out,usize capacity,int follow){(void)follow;if(strlen(path)>=capacity)return -1;strcpy(out,path);return 0;}
int volume_check(const char* path,u32 uid,u32 groups,int write){(void)path;(void)uid;(void)groups;(void)write;return 0;}
int fat32_path_volume(const char* path,usize* index,const char** inner){*index=0;*inner=path;if(!strncmp(path,"/mnt/",5)){path+=5;while(*path&&*path!='/')path++;*inner=path;}return 0;}
int fat32_get_mount_info(usize index,struct FsMountInfo* out){if(index)return 0;memset(out,0,sizeof(*out));strcpy(out->mount_path,"/");return 1;}
static int file(const char* p){for(int i=0;i<used;i++)if(!strcmp(files[i].path,p))return i;return -1;}
int fat32_is_dir(const char* p){int i=file(p);return i>=0&&files[i].dir;}
int fat32_is_file(const char* p){if(fail_database_lookup&&(!strcmp(p,DB_PATH)||!strcmp(p,DB_BACKUP))){io_errors++;return 0;}int i=file(p);return i>=0&&!files[i].dir;}
int fat32_mkdir(const char* p){if(file(p)>=0)return -1;assert(used<256);strcpy(files[used].path,p);files[used++].dir=1;return 0;}
int fat32_rmdir(const char* p){int i=file(p);if(i<0||!files[i].dir)return -1;for(int k=0;k<used;k++)if(k!=i&&prefix(files[k].path,p))return -1;files[i].path[0]=0;return 0;}
int fat32_write_file(const char* p,const void* data,usize n){if(fail_write||(fail_database_write&&!strcmp(p,DB_TEMP)))return -1;int i=file(p);if(i<0){i=used++;strcpy(files[i].path,p);}assert(n<DB_SIZE);memcpy(files[i].data,data,n);files[i].size=n;return 0;}
int fat32_read_file(const char* p,void* data,usize cap,usize* n){int i=file(p);if(i<0||files[i].size>cap)return -1;*n=files[i].size;memcpy(data,files[i].data,*n);return 0;}
int fat32_get_file_size(const char* p,usize* n){int i=file(p);if(i<0)return -1;*n=files[i].size;return 0;}
int fat32_delete_file(const char* p){int i=file(p);if(i<0)return -1;files[i].path[0]=0;return 0;}
int fat32_rename(const char* p,const char* q){int i=file(p);if(i<0||file(q)>=0)return -1;strcpy(files[i].path,q);return 0;}
int main(void){
    live[0]=live[1]=live[2]=1;ids[0]=ids[1]=ids[2]=1;
    assert(!users_init());struct UserRequest r={0};struct UserInfo info;char out[1024];
    assert(!users_control(USER_CURRENT,0,&info,sizeof(info))&&info.uid==1&&info.superadmin);
    media_readonly=1;
    assert(users_fs_prepare("/home/root/test.txt",out,sizeof(out),1)==STORAGE_MEDIA_READ_ONLY);
    assert(!users_fs_prepare("/home/root/test.txt",out,sizeof(out),0));
    media_readonly=0;
    assert(!users_fs_prepare("/home/root/test.txt",out,sizeof(out),1));
    strcpy(r.group,"first");assert(!users_control(USER_GROUP_ADD,&r,0,0));
    assert(group("first")==2);assert(!users_control(USER_GROUP_REMOVE,&r,0,0));
    strcpy(r.group,"second");assert(!users_control(USER_GROUP_ADD,&r,0,0));assert(group("second")==3);r.group[0]=0;
    strcpy(r.name,"alice");assert(!users_control(USER_CREATE,&r,0,0));
    assert(users_control(USER_CREATE,&r,0,0)==USER_EXISTS);
    strcpy(r.password,"spaces and a password");assert(!users_control(USER_RESETPASSWD,&r,0,0));
    assert(!strstr(files[file(DB_PATH)].data,r.password));
    struct Database loaded;assert(!parse(files[file(DB_PATH)].data,&loaded)&&loaded.next_uid==3);
    current=2;r.password[0]=0;assert(!users_control(USER_LOGIN,&r,0,0));assert(ids[1]==2&&ids[2]==2&&ids[0]==1);
    assert(!users_fs_prepare("~/desktop/../note.txt",out,sizeof(out),1)&&!strcmp(out,"/home/alice/note.txt"));
    const char* denied[]={"/home/root/secret","/home/alice/../root/secret","/HOME/_SYSTEM/users.json","/home/alice/../../SDOS/test","/SDOS./test","/mnt/disk/SDOS/test"};
    for(unsigned i=0;i<sizeof(denied)/sizeof(*denied);i++)assert(users_fs_prepare(denied[i],out,sizeof(out),1)<0);
    assert(!users_fs_prepare("/SDOS/TERM/CORE/TERMINAL.BIN",out,sizeof(out),0));
    assert(users_fs_prepare("/home/alice",out,sizeof(out),1)<0);
    assert(!users_can_control(0)&&users_can_control(1));
    strcpy(r.name,"root");assert(users_control(USER_LOGIN,&r,0,0)==USER_DENIED);assert(users_control(USER_RESETPASSWD,&r,0,0)==USER_DENIED);
    strcpy(r.name,"alice");strcpy(r.password,"wrong");assert(users_control(USER_LOGIN,&r,0,0)==USER_DENIED);
    strcpy(r.password,"spaces and a password");assert(!users_control(USER_LOGIN,&r,0,0));
    fail_write=1;strcpy(r.password,"new password");assert(users_control(USER_RESETPASSWD,&r,0,0)==USER_IO_ERROR);fail_write=0;
    strcpy(r.password,"spaces and a password");assert(!users_control(USER_LOGIN,&r,0,0));
    current=0;strcpy(r.group,"superadmin");assert(!users_control(USER_GROUP_ADD,&r,0,0));assert(users_control(USER_DELETE,&r,0,0)==USER_BUSY);
    current=2;strcpy(r.name,"root");r.password[0]=0;assert(!users_control(USER_LOGIN,&r,0,0));assert(ids[1]==1);
    current=0;strcpy(r.name,"alice");assert(!users_control(USER_DELETE,&r,0,0));assert(fat32_is_dir("/home/alice"));assert(users_control(USER_CREATE,&r,0,0)==USER_EXISTS);
    ready=0;assert(!users_init());assert(named("alice")<0&&db.next_uid==3);
    r=(struct UserRequest){0};strcpy(r.name,"scan-failed");int before=used;
    fail_uid_scan=1;assert(users_control(USER_CREATE,&r,0,0)==USER_IO_ERROR);fail_uid_scan=0;
    assert(used==before&&db.next_uid==3&&!fat32_is_dir("/home/scan-failed"));
    strcpy(r.name,"failed");fail_database_write=1;
    assert(users_control(USER_CREATE,&r,0,0)==USER_IO_ERROR);fail_database_write=0;
    assert(named("failed")<0&&db.next_uid==3&&fat32_is_dir("/home/failed"));
    int orphan=file("/sdos_vol/perms/user-3.json");assert(orphan>=0);
    assert(files[orphan].size==6&&!memcmp(files[orphan].data,"failed",6));
    strcpy(r.name,"replacement");assert(!users_control(USER_CREATE,&r,0,0));
    assert(db.users[named("replacement")].uid==4&&db.next_uid==5);
    assert(files[orphan].size==6&&!memcmp(files[orphan].data,"failed",6));
    int owner=file("/sdos_vol/perms/user-4.json");assert(owner>=0);
    assert(files[owner].size==11&&!memcmp(files[owner].data,"replacement",11));
    ready=0;assert(!users_init());assert(db.users[named("replacement")].uid==4&&db.next_uid==5);
    before=used;fail_database_lookup=1;ready=0;assert(users_init()<0&&!ready&&used==before);
    fail_database_lookup=0;assert(!users_init());assert(db.users[named("replacement")].uid==4);
    files[file(DB_PATH)].data[0]='!';ready=0;assert(users_init()<0&&!ready);
    current=1;assert(users_enter_recovery()<0&&!users_in_recovery());current=0;
    void* snapshot=malloc(sizeof(files));assert(snapshot);memcpy(snapshot,files,sizeof(files));before=used;
    assert(!users_enter_recovery()&&users_in_recovery());
    assert(users_init()<0&&users_enter_recovery()<0);
    assert(!users_control(USER_CURRENT,0,&info,sizeof(info))&&info.uid==0&&info.superadmin);
    assert(!strcmp(info.name,"_recovery")&&!strcmp(info.home,"/"));
    assert(users_control(USER_CREATE,&r,0,0)==USER_IO_ERROR);
    assert(users_control(USER_RESETPASSWD,&r,0,0)==USER_IO_ERROR);
    assert(users_control(USER_SETUP,0,0,0)==USER_IO_ERROR);
    assert(users_control(USER_LOGIN,&r,0,0)==USER_IO_ERROR);
    assert(!users_fs_prepare("~/SDOS/TERM/CORE/TERMINAL.BIN",out,sizeof(out),0));
    assert(!strcmp(out,"/SDOS/TERM/CORE/TERMINAL.BIN"));
    const char* unavailable[]={"/data/x","/HOME/_system/users.json","/programs/x","/mnt/sys/data/home/root",
        "/home/root/../root/x","/SDOS/../data/x","/__sdos_vol__/perms/.json"};
    for(unsigned i=0;i<sizeof(unavailable)/sizeof(*unavailable);i++){
        assert(users_fs_prepare(unavailable[i],out,sizeof(out),0)<0);
        assert(users_fs_prepare(unavailable[i],out,sizeof(out),1)<0);
    }
    media_readonly=1;assert(users_fs_prepare("/report.txt",out,sizeof(out),1)==STORAGE_MEDIA_READ_ONLY);
    assert(!users_fs_prepare("/SDOS/CONFIG/KERNEL.INI",out,sizeof(out),0));
    assert(used==before&&!memcmp(snapshot,files,sizeof(files)));free(snapshot);
    puts("PASS recovery identity: no database writes/reset, blocked account changes/DATA/aliases, preserved read-only media");
    puts("PASS users: persistence, salted hashes, login scope, permissions, traversal, groups, I/O rollback, orphan UID reservation, fail-closed corruption");
}
