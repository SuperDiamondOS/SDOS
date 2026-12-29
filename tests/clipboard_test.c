#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/kernel/core/users/users.c"
#include "../src/kernel/core/desktop/clipboard_store.h"

static int current=1;
static u32 ids[4]={0,10,10,20};
int task_current(void){return current;}
u32 task_uid(int id){return ids[id];}
int task_fs_is_internal(void){return 0;}
int fs_dispatch_path(const char* path){return !strncmp(path,"/mnt/cd",7);}
int volume_resolve(const char* path,char* out,usize cap,int follow){(void)follow;return users_normalize_path(path,out,cap);}
int volume_is_metadata(const char* path){return strstr(path,"/__sdos_vol__")!=0;}
int fat32_path_readonly(const char* path){(void)path;return 0;}
int fs_dispatch_access(const char* path,u32 uid,u32 groups,int write){(void)path;(void)uid;(void)groups;(void)write;return 1;}
void volume_note_write(const char* path){(void)path;}
int fat32_path_volume(const char* path,usize* index,const char** inner){*index=0;*inner=path;return 0;}
int volume_virtual_permissions(void){return 0;}
int volume_resolve_system(const char* path,char* out,usize cap){return volume_resolve(path,out,cap,1);}
int volume_group_right(const char* path,u32 groups,int write){(void)path;(void)groups;(void)write;return 0;}
int volume_ring0(const char* path,u32 uid,u32 groups){(void)path;(void)uid;(void)groups;return 1;}
int volume_device_right(u32 bit,u32 uid,u32 groups){(void)bit;(void)uid;(void)groups;return 1;}
int volume_rule_get(struct UserPermissionRequest* r){(void)r;return USER_NOT_FOUND;}
int volume_rule_set(const struct UserPermissionRequest* r){(void)r;return USER_IO_ERROR;}
int volume_check(const char* path,u32 uid,u32 groups,int write){(void)uid;(void)groups;(void)write;return strstr(path,"/denied")?-1:0;}
int fat32_canonical_path(const char* path,char* out,usize cap){
    assert(!fs_dispatch_path(path));
    if(!strcmp(path,"/ALIAS~1"))path="/home/alice/docs";
    return users_normalize_path(path,out,cap);
}
int volume_readlink(const char* path,char* out,usize cap){(void)out;(void)cap;return strstr(path,"/link")?0:-1;}

static struct ClipboardData get(void) {
    struct ClipboardData out;
    memset(&out,0xcc,sizeof(out));
    assert(!clipboard_control(DESK_CLIPBOARD_GET,&out,sizeof(out)));
    for(u32 i=out.length;i<CLIPBOARD_CAPACITY;i++)assert(!out.data[i]);
    return out;
}
static void set(u32 format,const char* data) {
    struct ClipboardData in={.format=format,.length=(u32)strlen(data)};
    memcpy(in.data,data,in.length+1);
    assert(!clipboard_control(DESK_CLIPBOARD_SET,&in,sizeof(in)));
    memset(&in,0xdd,sizeof(in)); /* No retained app pointer. */
}
int main(void) {
    ready=1;
    db.users[0]=(struct Account){.uid=10,.groups=2,.name="alice",.home="/home/alice"};
    db.users[1]=(struct Account){.uid=20,.groups=1,.name="root",.home="/home/root"};
    assert(get().format==CLIPBOARD_EMPTY);
    _Static_assert(sizeof(struct ClipboardData)==1032,"legacy ABI");
    set(CLIPBOARD_FILE,"/home/alice//docs/./old/../note.txt");
    current=2;
    struct ClipboardData out=get();
    assert(out.format==CLIPBOARD_FILE&&!strcmp(out.data,"/home/alice/docs/note.txt"));
    ids[1]=999; /* Copying process can exit or change identity. */
    assert(get().format==CLIPBOARD_FILE);
    current=3;assert(get().format==CLIPBOARD_EMPTY); /* Even root cannot read Alice's slot. */
    set(CLIPBOARD_TEXT,"private root text");
    current=2;assert(!strcmp(get().data,"/home/alice/docs/note.txt"));
    assert(!clipboard_control(DESK_CLIPBOARD_CLEAR,0,0));
    assert(get().format==CLIPBOARD_EMPTY);
    set(CLIPBOARD_TEXT,"hello\nworld");
    assert(!strcmp(get().data,"hello\nworld"));
    set(CLIPBOARD_TEXT,"caf\xc3\xa9");assert(!strcmp(get().data,"caf\xc3\xa9"));
    set(CLIPBOARD_TEXT,"");assert(get().format==CLIPBOARD_TEXT);

    struct ClipboardData bad={.format=CLIPBOARD_FILE,.length=8,.data="relative"};
    assert(clipboard_control(DESK_CLIPBOARD_SET,&bad,sizeof(bad))==CLIPBOARD_INVALID);
    const char* invalid[]={"/", "/a/../", "/bad\\name", "/bad:name", "/bad.", "/bad "};
    for(unsigned i=0;i<sizeof(invalid)/sizeof(*invalid);i++) {
        bad=(struct ClipboardData){.format=CLIPBOARD_FILE,.length=(u32)strlen(invalid[i])};
        strcpy(bad.data,invalid[i]);
        assert(clipboard_control(DESK_CLIPBOARD_SET,&bad,sizeof(bad))==CLIPBOARD_INVALID);
    }
    bad=(struct ClipboardData){.format=CLIPBOARD_TEXT,.length=1023};
    memset(bad.data,'x',1023);
    assert(!clipboard_control(DESK_CLIPBOARD_SET,&bad,sizeof(bad))&&get().length==1023);
    bad.length=1024;assert(clipboard_control(DESK_CLIPBOARD_SET,&bad,sizeof(bad))<0);
    bad.length=2;bad.data[0]=0;bad.data[2]=0;
    assert(clipboard_control(DESK_CLIPBOARD_SET,&bad,sizeof(bad))<0);
    bad.length=1;bad.data[0]='x';bad.data[1]='x';
    assert(clipboard_control(DESK_CLIPBOARD_SET,&bad,sizeof(bad))<0);
    bad.format=99;assert(clipboard_control(DESK_CLIPBOARD_SET,&bad,sizeof(bad))<0);
    assert(clipboard_control(DESK_CLIPBOARD_GET,&out,sizeof(out)-1)<0);
    assert(clipboard_control(DESK_CLIPBOARD_SET,0,sizeof(out))<0);
    assert(clipboard_control(DESK_CLIPBOARD_CLEAR,&out,sizeof(out))<0);
    assert(clipboard_control(999,&out,sizeof(out))<0);
    assert(get().length==1023); /* Rejected input never replaces the old value. */
    bad=(struct ClipboardData){.format=CLIPBOARD_FILE,.length=512};
    memset(bad.data,'a',512);bad.data[0]='/';
    assert(clipboard_control(DESK_CLIPBOARD_SET,&bad,sizeof(bad))==CLIPBOARD_INVALID);

    db.users[1].uid=0;ids[3]=0;current=3;
    assert(get().format==CLIPBOARD_EMPTY);set(CLIPBOARD_TEXT,"UID zero");
    assert(!strcmp(get().data,"UID zero"));
    db.users[0].name[0]=0;get(); /* Deleted users are reclaimed, not leaked. */
    db.users[0]=(struct Account){.uid=30,.groups=2,.name="bob"};
    current=2;ids[2]=30;assert(get().format==CLIPBOARD_EMPTY);
    ids[2]=999;assert(clipboard_control(DESK_CLIPBOARD_GET,&out,sizeof(out))==CLIPBOARD_DENIED);
    ids[2]=30;storage_ready=1;
    set(CLIPBOARD_FILE,"/mnt/cd/PHOTO.JPG");assert(!strcmp(get().data,"/mnt/cd/PHOTO.JPG"));
    struct ClipboardData multi={.format=CLIPBOARD_FILES};
    const char refs[]="/ALIAS~1\0/home/alice/b.txt\0";
    multi.length=sizeof(refs)-1;memcpy(multi.data,refs,sizeof(refs));
    assert(!clipboard_control(DESK_CLIPBOARD_SET,&multi,sizeof(multi)));
    out=get();assert(out.format==CLIPBOARD_FILES);
    assert(!strcmp(out.data,"/home/alice/docs")&&!strcmp(out.data+strlen(out.data)+1,"/home/alice/b.txt"));
    multi.data[0]=0;assert(clipboard_control(DESK_CLIPBOARD_SET,&multi,sizeof(multi))==CLIPBOARD_INVALID);
    assert(get().format==CLIPBOARD_FILES);
    strcpy(multi.data,"/link");multi.length=6;
    assert(clipboard_control(DESK_CLIPBOARD_SET,&multi,sizeof(multi))==CLIPBOARD_INVALID);
    ready=0;assert(clipboard_control(DESK_CLIPBOARD_GET,&out,sizeof(out))==CLIPBOARD_DENIED);
    puts("PASS clipboard: real UID isolation, two process identities, owned snapshots, text, bounds, canonical paths, deleted users");
}
