/* App users, permission rules and the AppOS mode on real FAT32 volumes. */
#define main volume_main
#include "volume_test.c"
#undef main
static int spawned;static u32 spawned_uid;static char spawned_path[1024];
int users_spawn_app(const char* path,const char* args,u32 uid){(void)args;strcpy(spawned_path,path);spawned_uid=uid;return spawned=77;}
static int control(u32 op,void* request,usize size){return users_control(op,(const struct UserRequest*)request,(struct UserInfo*)request,size);}
static struct UserAppRequest app(void){struct UserAppRequest r={.size=sizeof(r)};return r;}
static int rule(const char* path,u32 kind,u32 id,int read,int write,int ring0){
    struct UserPermissionRequest r={.size=sizeof(r),.kind=kind,.id=id,.read=read,.write=write,.ring0=ring0};strcpy(r.path,path);
    return control(USER_PERMISSION_SET,&r,sizeof(r));
}
static int may_write(const char* path){int ok=!fat32_write_file(path,"x",1);if(ok)assert(!fat32_delete_file(path));return ok;}
static void as(int task,u32 uid){current=task;ids[task]=uid;}
int main(int argc,char** argv){
    assert(argc==2);
    FILE* f=fopen(argv[1],"rb");assert(f);fseek(f,0,SEEK_END);image_size=(usize)ftell(f);rewind(f);image=malloc(image_size);assert(fread(image,1,image_size,f)==image_size);fclose(f);
    ids[0]=1;live[0]=live[1]=live[2]=1;current=0;
    assert(fat32_init()&&!volume_init()&&!users_init());
    create_user("alice");create_user("bob");                      /* 2 and 3 */
    struct UserRequest g={0};strcpy(g.group,"cooks");assert(!users_control(USER_GROUP_ADD,&g,0,0));
    assert(!fat32_mkdir("/data/apps")&&!fat32_mkdir("/data/apps/note")&&!fat32_mkdir("/data/shared")&&!fat32_mkdir("/home/alice/data"));
    write_text("/data/apps/note/MAIN.BIN","code");write_text("/home/alice/private.txt","p");write_text("/data/shared/a.txt","s");write_text("/SDOS/readme.txt","r");
    assert(!rule("/data/apps",0,0,1,-1,-1));                      /* everyone reads the programs */
    struct UserAppRequest a=app();strcpy(a.name,"note");a.owner=2;strcpy(a.home,"/home/alice/data");
    strcpy(a.grants[0].path,"/data/apps/note");strcpy(a.grants[1].path,"/home/alice/data");a.grants[1].write=1;
    as(1,2);assert(control(USER_APP_CREATE,&a,sizeof(a))==USER_DENIED);
    as(0,1);assert(!control(USER_APP_CREATE,&a,sizeof(a)));u32 one=a.auid;assert(one==0xfffffffeU);
    struct UserAppRequest b=a;b.owner=3;strcpy(b.home,"/data/shared");memset(b.grants,0,sizeof(b.grants));assert(!control(USER_APP_CREATE,&b,sizeof(b))&&b.auid==one-1);
    b=app();strcpy(b.name,"x");b.owner=99;strcpy(b.home,"/data/shared");assert(control(USER_APP_CREATE,&b,sizeof(b))==USER_INVALID);
    b.owner=2;strcpy(b.home,"/data/nothing");assert(control(USER_APP_CREATE,&b,sizeof(b))==USER_INVALID);
    /* who may start it, and from where */
    as(1,2);a=app();a.auid=one;strcpy(a.path,"/data/apps/note/MAIN.BIN");assert(!control(USER_APP_RUN,&a,sizeof(a))&&a.pid==77&&spawned_uid==one);
    strcpy(a.path,"/home/alice/data/MAIN.BIN");assert(control(USER_APP_RUN,&a,sizeof(a))==USER_DENIED);
    strcpy(a.path,"/data/apps/note/../../shared/a.txt");assert(control(USER_APP_RUN,&a,sizeof(a))==USER_DENIED);
    strcpy(a.path,"/data/apps/note/MAIN.BIN");as(1,3);assert(control(USER_APP_RUN,&a,sizeof(a))==USER_DENIED);
    a.index=0;assert(!control(USER_APP_LIST,&a,sizeof(a))&&a.auid==one-1);a.index=1;assert(control(USER_APP_LIST,&a,sizeof(a))==USER_NOT_FOUND);
    /* the app itself */
    as(2,one);
    u32 uid,groups;assert(users_identity(&uid,&groups)&&uid==one&&!groups&&users_owner(uid)==2);
    struct UserInfo info;assert(!users_control(USER_CURRENT,0,&info,sizeof(info))&&info.uid==one&&!strcmp(info.name,"note")&&!info.superadmin&&!strcasecmp(info.home,"/data/home/alice/data"));
    write_text("~/mine.txt","hello");read_equals("/home/alice/data/mine.txt","hello");read_equals("/data/home/alice/data/mine.txt","hello");
    read_equals("/data/apps/note/MAIN.BIN","code");assert(!may_write("/data/apps/note/new.txt")&&fat32_delete_file("/data/apps/note/MAIN.BIN"));
    assert(!fat32_is_file("/home/alice/private.txt")&&!fat32_is_file("~/../private.txt")&&!fat32_is_file("/data/shared/a.txt")&&!fat32_is_dir("/home/alice")&&!fat32_is_dir("/home/bob"));
    assert(!may_write("/data/shared/b.txt")&&!may_write("/x.txt")&&!may_write("/SDOS/x.txt")&&!may_write("/home/alice/x.txt"));
    read_equals("/SDOS/readme.txt","r");assert(fat32_is_dir("/data/apps")&&fat32_is_dir("/")&&fat32_is_dir("~"));
    assert(fat32_rmdir("~")&&fat32_rename("~","/data/home/alice/data2"));
    assert(!volume_symlink("/home/alice/private.txt","~/escape"));assert(!fat32_is_file("~/escape"));
    assert(!volume_symlink("mine.txt","~/link"));read_equals("~/link","hello");
    struct UserRequest r={0};strcpy(r.name,"alice");assert(users_control(USER_LOGIN,&r,0,0)==USER_DENIED&&users_control(USER_AUTHENTICATE,&r,&info,sizeof(info))==USER_DENIED&&users_control(USER_CREATE,&r,0,0)==USER_DENIED);
    a=app();a.auid=one;strcpy(a.path,"/data/apps/note/MAIN.BIN");assert(control(USER_APP_RUN,&a,sizeof(a))==USER_DENIED);
    assert(rule("/data/shared",1,one,1,1,-1)==USER_DENIED);
    /* a person may end its apps, nobody else may, and the app not the person */
    ids[1]=2;assert(!users_can_control(1)&&users_can_control(2));as(1,2);assert(users_can_control(2));as(1,3);assert(!users_can_control(2));
    /* a data folder that its owner made a link to something of others gives nothing */
    as(1,2);assert(!volume_symlink("/home/bob","/home/alice/trick"));
    as(0,1);write_text("/home/bob/s.txt","bob");a=app();strcpy(a.name,"trick");a.owner=2;strcpy(a.home,"/home/alice/trick");strcpy(a.grants[0].path,"/home/alice/trick");a.grants[0].write=1;
    assert(!control(USER_APP_CREATE,&a,sizeof(a)));as(2,a.auid);assert(!fat32_is_file("~/s.txt")&&!fat32_is_file("/home/bob/s.txt")&&!may_write("/home/bob/x.txt"));
    /* groups */
    as(0,1);a=app();a.auid=one;strcpy(a.group,"superadmin");assert(control(USER_APP_GROUP_ADD,&a,sizeof(a))==USER_DENIED);
    strcpy(a.group,"cooks");assert(!control(USER_APP_GROUP_ADD,&a,sizeof(a)));
    assert(!rule("/data/shared",2,2,1,0,-1));
    as(2,one);read_equals("/data/shared/a.txt","s");assert(!may_write("/data/shared/b.txt"));
    as(0,1);assert(!rule("/data/shared",2,2,1,1,-1));as(2,one);assert(may_write("/data/shared/b.txt"));
    as(0,1);assert(!control(USER_APP_GROUP_REMOVE,&a,sizeof(a)));as(2,one);assert(!fat32_is_file("/data/shared/a.txt"));
    /* permission rules: added, changed, listed, removed */
    as(0,1);assert(!rule("/data/shared",1,2,1,1,-1)&&!rule("/data/shared",0,0,0,-1,-1));
    as(1,2);assert(may_write("/data/shared/c.txt"));as(1,3);assert(!fat32_is_file("/data/shared/a.txt"));
    as(0,1);struct UserPermissionRequest q={.size=sizeof(q)};strcpy(q.path,"/data/shared");int kinds=0;
    for(;!control(USER_PERMISSION_GET,&q,sizeof(q));q.index++)kinds|=1<<q.kind;
    assert(kinds==7&&q.index==3);
    assert(!rule("/data/shared",0,0,-1,-1,-1)&&!rule("/data/shared",1,2,-1,-1,-1)&&!rule("/data/shared",2,2,-1,-1,-1));
    q.index=0;assert(control(USER_PERMISSION_GET,&q,sizeof(q))==USER_NOT_FOUND);
    assert(rule("/data/shared",0,0,-1,-1,-1)==USER_NOT_FOUND&&rule("/data/none.txt",0,0,1,1,1)==USER_NOT_FOUND&&rule("/data/__sdos_vol__/perms",0,0,1,1,1)<0);
    assert(!rule("/home/alice",0,0,0,0,0));as(1,2);read_equals("~/private.txt","p");          /* the rest of that file stays */
    /* ring 0 */
    write_text("/home/alice/data/r0.bin","0");as(1,2);assert(users_run_allowed("/SDOS/readme.txt",1)&&users_run_allowed("~/data/r0.bin",1));      /* allowed while no rule says no */
    as(0,1);assert(!rule("/home/alice/data",1,2,-1,-1,0));as(1,2);assert(!users_run_allowed("~/data/r0.bin",1)&&users_run_allowed("~/data/r0.bin",0));
    as(0,1);assert(users_run_allowed("/home/alice/data/r0.bin",1));
    assert(!rule("/SDOS/readme.txt",0,0,-1,-1,0)&&!rule("/SDOS/readme.txt",1,3,-1,-1,1));
    as(1,2);assert(!users_run_allowed("/SDOS/readme.txt",1)&&users_run_allowed("/SDOS/readme.txt",0));as(1,3);assert(users_run_allowed("/SDOS/readme.txt",1));
    as(2,one);assert(!users_run_allowed("/SDOS/readme.txt",1)&&!users_run_allowed("/data/apps/note/MAIN.BIN",1)&&users_run_allowed("/data/apps/note/MAIN.BIN",0)&&!users_run_allowed("/home/alice/private.txt",0));
    as(0,1);assert(!rule("/SDOS/readme.txt",0,0,-1,-1,-1));as(2,one);assert(users_run_allowed("/SDOS/readme.txt",1));
    for(int skip=0;skip<40;skip++){volume_note_write("/__sdos_vol__/perms/.json");fail_read_after=skip;(void)users_fs_prepare("/home/bob/x",spawned_path,sizeof(spawned_path),0);assert(!fat32_is_file("/home/alice/private.txt"));fail_read_after=-1;}
    /* AppOS */
    struct UserAppModeRequest m={.size=sizeof(m),.on=1};as(1,2);assert(control(USER_APP_MODE,&m,sizeof(m))==USER_DENIED);
    as(0,1);write_text("/home/root/t.bin","t");m=(struct UserAppModeRequest){.size=sizeof(m),.on=1};assert(!control(USER_APP_MODE,&m,sizeof(m))&&m.on==1);
    if(!fat32_is_dir("/data/programs"))assert(!fat32_mkdir("/data/programs"));
    assert(!fat32_mkdir("/data/sdosappbox")&&!fat32_mkdir("/data/sdosappbox/apps"));write_text("/data/programs/p.bin","p");write_text("/data/sdosappbox/apps/a.bin","a");
    assert(users_run_allowed("/SDOS/readme.txt",1)&&users_run_allowed("/data/programs/p.bin",1)&&users_run_allowed("~/t.bin",1)&&!users_run_allowed("/home/alice/data/r0.bin",0)&&!users_run_allowed("/data/apps/note/MAIN.BIN",0));
    assert(users_run_allowed("/data/sdosappbox/apps/a.bin",0)&&!users_run_allowed("/data/sdosappbox/apps/a.bin",1));
    as(1,2);assert(!users_run_allowed("~/private.txt",0)&&users_run_allowed("/data/programs/p.bin",0));
    m=(struct UserAppModeRequest){.size=sizeof(m)};strcpy(m.path,"~/private.txt");assert(!control(USER_APP_MODE,&m,sizeof(m))&&m.on==1&&!m.allowed);
    /* rights and the rules of /dev/allow (real folders here: fs_dispatch.c is not part of this test) */
    as(0,1);assert(!fat32_mkdir("/dev")&&!fat32_mkdir("/dev/allow"));write_text("/dev/allow/network","");write_text("/dev/allow/audio","");
    assert(users_right(USER_RIGHT_NETWORK));as(1,2);assert(users_right(USER_RIGHT_NETWORK)&&users_right(USER_RIGHT_AUDIO));
    as(2,one);assert(!users_right(USER_RIGHT_NETWORK)&&!users_right(USER_RIGHT_ALL_FILES));
    a=app();a.auid=one;a.index=USER_RIGHT_NETWORK;assert(control(USER_APP_RIGHTS,&a,sizeof(a))==USER_DENIED);as(1,2);assert(control(USER_APP_RIGHTS,&a,sizeof(a))==USER_DENIED);
    as(0,1);assert(!control(USER_APP_RIGHTS,&a,sizeof(a)));as(2,one);assert(users_right(USER_RIGHT_NETWORK)&&!users_right(USER_RIGHT_AUDIO));
    as(0,1);assert(!rule("/dev/allow/network",1,2,0,-1,-1));as(1,2);assert(!users_right(USER_RIGHT_NETWORK)&&users_right(USER_RIGHT_AUDIO));
    as(1,3);assert(users_right(USER_RIGHT_NETWORK));as(2,one);assert(!users_right(USER_RIGHT_NETWORK));       /* never more than its person */
    as(0,1);assert(users_right(USER_RIGHT_NETWORK)&&!rule("/dev/allow",0,0,0,-1,-1)&&!rule("/dev/allow/network",1,2,1,-1,-1));
    as(1,2);assert(users_right(USER_RIGHT_NETWORK)&&!users_right(USER_RIGHT_AUDIO));as(1,3);assert(!users_right(USER_RIGHT_NETWORK));
    as(0,1);assert(!rule("/dev/allow",0,0,-1,-1,-1)&&!rule("/dev/allow/network",1,2,-1,-1,-1)&&!rule("/",0,0,0,0,-1));as(1,3);assert(users_right(USER_RIGHT_NETWORK));
    as(0,1);assert(!rule("/",0,0,1,0,-1));
    /* ACCESS_ALL_FILES: like its person, without the rights of an administrator */
    write_text("/home/alice/private.txt","p");as(2,one);assert(!fat32_is_file("/home/alice/private.txt")&&!may_write("/home/alice/x.txt"));
    as(0,1);a.index=USER_RIGHT_ALL_FILES;assert(!control(USER_APP_RIGHTS,&a,sizeof(a)));
    as(2,one);read_equals("/home/alice/private.txt","p");assert(may_write("/home/alice/x.txt")&&may_write("/data/home/alice/x.txt"));read_equals("/data/shared/a.txt","s");
    assert(!fat32_is_file("/home/bob/s.txt")&&!may_write("/home/bob/x.txt")&&!may_write("/data/shared/b.txt")&&!may_write("/SDOS/x.txt")&&!may_write("/x.txt")&&!may_write("/data/apps/note/new.txt"));
    assert(fat32_rmdir("/home/alice")&&!fat32_is_file("/home/_system/users.json")&&!fat32_is_file("/data/__sdos_vol__/perms/.json"));
    as(0,1);strcpy(r.name,"alice");strcpy(r.group,"superadmin");assert(!users_control(USER_GROUP_ADD,&r,0,0));
    as(1,2);read_equals("/home/bob/s.txt","bob");as(2,one);read_equals("/home/alice/private.txt","p");
    assert(!fat32_is_file("/home/_system/users.json")&&!fat32_is_file("/home/bob/s.txt")&&!may_write("/SDOS/x.txt")&&!may_write("/x.txt")&&!may_write("/data/apps/note/new.txt"));
    as(0,1);assert(!users_control(USER_GROUP_REMOVE,&r,0,0));r.group[0]=0;
    assert(!rule("/dev/allow",1,2,0,-1,-1));as(2,one);assert(!fat32_is_file("/home/alice/private.txt"));as(0,1);assert(!rule("/dev/allow",1,2,-1,-1,-1));
    a.index=0;assert(!control(USER_APP_RIGHTS,&a,sizeof(a)));as(2,one);assert(!fat32_is_file("/home/alice/private.txt"));
    /* the end */
    as(0,1);a=app();a.auid=one;assert(control(USER_APP_DELETE,&a,sizeof(a))==USER_BUSY);
    strcpy(r.name,"alice");ids[1]=1;assert(users_control(USER_DELETE,&r,0,0)==USER_BUSY);
    ids[2]=1;assert(!users_control(USER_DELETE,&r,0,0)&&!users_uid_exists(one));assert(control(USER_APP_DELETE,&a,sizeof(a))==USER_NOT_FOUND);
    ids[2]=one;current=2;assert(!users_identity(&uid,&groups)&&!fat32_is_file("/SDOS/readme.txt"));
    puts("PASS app users, groups, permission rules, ring 0 permissions, AppOS mode, rights and all files");
    free(image);
}