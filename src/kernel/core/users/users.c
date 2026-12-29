#include "users.h"
#include "fs_dispatch.h"
#include "task.h"
#include "fat32.h"
#include "kernel_api.h"
#include "password.h"
#include "volume.h"
#include "rights.h"
#define ACCOUNT_MAX 32
#define GROUP_MAX 16
#define DB_SIZE 32768
#define ROUNDS 600000U
#define DB_PATH "/home/_system/users.json"
#define DB_BACKUP "/home/_system/users.bak"
#define DB_TEMP "/home/_system/users.tmp"
struct Account {u32 uid,groups,locked,service;char name[32],home[64];u8 salt[16],hash[32];};
struct Database {u32 next_uid,sequence,used_groups;char groups[GROUP_MAX][32];struct Account users[ACCOUNT_MAX];};
/* The hashes move to the kernel heap, which programs cannot read (x86_64). */
static struct Database first_db;
static struct Database* db_place=&first_db;
#define db (*db_place)
static int ready,busy,storage_ready;
static int recovery_mode;
static const char* init_failure;
const char* users_init_error(void){return init_failure;}
void users_fs_internal(int change){task_fs_internal(change);}
int users_fs_is_internal(void){return task_fs_is_internal();}
/* Password work remains non-cancellable inside the API, but other apps run. */
void password_progress(void){if(ready)task_yield();}
static int eq(const char* a,const char* b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static usize length(const char* a){usize n=0;while(a[n])n++;return n;}
static void copy(char* a,const char* b){while((*a++=*b++)){} }
static void clear(void* p,usize n){volatile u8* q=p;while(n--)*q++=0;}
static int valid(const char* s){usize n=0;while(s[n]){char c=s[n++];if(n>31||!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_'||c=='-'))return 0;}return n>0;}
static int terminated(const char* p,usize n){for(usize i=0;i<n;i++)if(!p[i])return 1;return 0;}
static void hide_database(void){
    struct Database* to=db_place==&first_db?kernel_api_mem_alloc(sizeof(*to)):0;
    if(to){*to=first_db;db_place=to;clear(&first_db,sizeof(first_db));}
}
static int uid_index(u32 uid){for(int i=0;i<ACCOUNT_MAX;i++)if(*db.users[i].name&&db.users[i].uid==uid)return i;return -1;}
static int named(const char* name){for(int i=0;i<ACCOUNT_MAX;i++)if(eq(db.users[i].name,name)&&*name)return i;return -1;}
static int group(const char* name){for(int i=0;i<GROUP_MAX;i++)if(eq(db.groups[i],name)&&*name)return i;return -1;}
static int person_check(const char* path,u32 uid,u32 groups,int write);
static int admin(void){int i=uid_index(task_uid(task_current()));return ready&&i>=0&&(db.users[i].groups&1);}
static struct AppUser* app_current(void);
static int app_identity(u32* uid,u32* groups);
int users_identity(u32* uid,u32* groups){int i=uid_index(task_uid(task_current()));if(!ready)return 0;if(i<0)return app_identity(uid,groups);*uid=db.users[i].uid;*groups=db.users[i].groups;return 1;}
int users_in_recovery(void){return recovery_mode;}
int users_enter_recovery(void){
    if(ready||busy||task_current()!=0)return -1;
    if(task_set_uid(task_current(),0U))return -1;
    clear(&db,sizeof(db));
    copy(db.groups[0],"superadmin");db.used_groups=1;
    copy(db.users[0].name,"_recovery");copy(db.users[0].home,"/");
    db.users[0].groups=1;db.users[0].locked=1;db.users[0].service=1;
    storage_ready=0;ready=1;recovery_mode=1;init_failure=0;
    return 0;
}
int users_can_control(int id){u32 uid=task_uid(task_current());return task_live(id)&&(admin()||task_uid(id)==uid||users_owner(task_uid(id))==uid);}
static void home(const char* name,char out[64]){copy(out,"/home/");copy(out+6,name);}
int users_uid_exists(u32 uid){return ready&&(uid_index(uid)>=0||users_owner(uid)!=uid);}
/* A server's thread signs in for one connection only, and a remote shell never
   changes the user of the server that started it. */
extern int kernel_api_process_task(int task) __attribute__((weak));
extern int pty_same_console(int a,int b) __attribute__((weak));
static int login_parent(void){
    int task=task_current(),parent=task_parent(task);
    if(parent<=0||(kernel_api_process_task&&kernel_api_process_task(task)!=task)||
       (pty_same_console&&!pty_same_console(task,parent)))return -1;
    return parent;
}
__attribute__((weak)) int users_spawn_as(const char* path,const char* args,u32 uid){(void)path;(void)args;(void)uid;return -1;}
__attribute__((weak)) int users_spawn_app(const char* path,const char* args,u32 uid){(void)path;(void)args;(void)uid;return -1;}
__attribute__((weak)) int users_spawn_on(const char* path,const char* args,u32 uid,int on){(void)path;(void)args;(void)uid;(void)on;return -1;}
static void info(int i,struct UserInfo* out){
    clear(out,sizeof(*out));out->uid=db.users[i].uid;out->superadmin=(db.users[i].groups&1)!=0;out->locked=db.users[i].locked;
    copy(out->name,db.users[i].name);copy(out->home,db.users[i].home);
    for(int g=0;g<GROUP_MAX;g++)if(db.users[i].groups&(1U<<g)){usize n=length(out->groups);if(n)out->groups[n++]=' ';copy(out->groups+n,db.groups[g]);}
}
static int prefix(const char* path,const char* name){
    while(*name){char c=*path++,d=*name++;if(c>='A'&&c<='Z')c+=32;if(d>='A'&&d<='Z')d+=32;if(c!=d)return 0;}return !*path||*path=='/';
}
__attribute__((weak)) int kernel_api_cwd_get(char* out,usize size);
#include "auid.h"
static int app_identity(u32* uid,u32* groups){struct AppUser* a=app_current();if(!a)return 0;*uid=a->auid;*groups=a->groups;return 1;}
int users_normalize_path(const char* path,char* out,usize cap){
    if(!path||!out||cap<2)return -1;
    char expanded[1024];usize n=0;
    if(*path!='/'&&*path!='~'&&kernel_api_cwd_get){
        /* Relative: from the calling process' current directory. */
        if(kernel_api_cwd_get(expanded,sizeof(expanded)))return -1;
        n=length(expanded);if(n>1){if(n+1>=sizeof(expanded))return -1;expanded[n++]='/';}
    }else if(*path=='~'){
        int i=uid_index(task_uid(task_current()));struct AppUser* app=app_current();if(!ready||(i<0&&!app)||(path[1]&&path[1]!='/'))return -1;
        copy(expanded,app?app->home:db.users[i].home);n=length(expanded);path++;
    }
    while(*path){if(n+1>=sizeof(expanded))return -1;expanded[n++]=*path++;}expanded[n]=0;
    if(expanded[0]!='/')return -1;
    path=expanded;n=1;out[0]='/';
    while(*path){
        while(*path=='/')path++;const char* part=path;while(*path&&*path!='/')path++;usize len=(usize)(path-part);
        if(!len||(len==1&&part[0]=='.'))continue;
        if(len==2&&part[0]=='.'&&part[1]=='.'){while(n>1&&out[n-1]!='/')n--;if(n>1)n--;continue;}
        if(part[len-1]==' '||part[len-1]=='.')return -1;
        if(n>1){if(n+1>=cap)return -1;out[n++]='/';}
        for(usize j=0;j<len;j++){if(n+1>=cap||part[j]=='\\'||(u8)part[j]<32||part[j]==':')return -1;out[n++]=part[j];}
    }
    out[n]=0;
    return 0;
}
/* What a person may do with a resolved path: nobody else's home, then the rules. */
static int person_check(const char* path,u32 uid,u32 groups,int write){
    usize mount;const char* p;if(fat32_path_volume(path,&mount,&p))return -1;
    if(volume_virtual_permissions()&&write&&prefix(p,"/sdos"))return -1;
    if(volume_virtual_permissions()){
        /* Compare resolved volume + path, so /home and /data/home aliases
           enforce identical isolation, including custom service homes. */
        for(int i=0;i<ACCOUNT_MAX;i++)if(*db.users[i].name){
            char resolved[1024];usize v;const char* local;
            if(volume_resolve(db.users[i].home,resolved,sizeof(resolved),1)||fat32_path_volume(resolved,&v,&local))return -1;
            if(v==mount&&prefix(p,local)){
                if(db.users[i].uid!=uid||(write&&length(p)==length(local)))return -1;
            }
        }
    }
    return volume_check(path,uid,groups,write);
}
int users_fs_prepare_mode(const char* path,char* out,usize cap,int write,int follow_last){
    char normalized[1024];if(users_normalize_path(path,normalized,sizeof(normalized)))return -1;
    if(recovery_mode&&!users_fs_is_internal()){
        usize volume;const char* inner;
        if(prefix(normalized,"/data")||prefix(normalized,"/home")||prefix(normalized,"/programs")||
           fat32_path_volume(normalized,&volume,&inner)||volume)return STORAGE_IO;
        if(prefix(inner,"/data")||prefix(inner,"/home")||prefix(inner,"/programs"))return STORAGE_IO;
        if(volume_is_metadata(normalized)||length(normalized)>=cap)return -1;
        if(write&&fat32_path_readonly(normalized))return STORAGE_MEDIA_READ_ONLY;
        copy(out,normalized);return 0;
    }
    if(users_fs_is_internal()||!storage_ready){if(length(normalized)>=cap)return -1;copy(out,normalized);return 0;}
    if(volume_resolve(normalized,out,cap,follow_last))return -1;
    if(volume_is_metadata(out))return -1;
    if(write&&fat32_path_readonly(out))return STORAGE_MEDIA_READ_ONLY;
    u32 storage_uid=0,storage_groups=0;users_identity(&storage_uid,&storage_groups);
    int app=users_app_access(out,write);if(app<0)return -1;
    /* What an app may touch, it touches for its owner. */
    if(!app){storage_uid=users_owner(storage_uid);int o=uid_index(storage_uid);storage_groups=o<0?0:db.users[o].groups;}
    int storage_access=fs_dispatch_access(out,storage_uid,storage_groups,write);
    if(storage_access<=0)return storage_access;
    if(write)volume_note_write(out);
    if(!ready||!app||admin())return 0;
    u32 uid,groups;if(!users_identity(&uid,&groups))return -1;
    return person_check(out,uid,groups,write);
}
int users_fs_prepare(const char* path,char* out,usize cap,int write){return users_fs_prepare_mode(path,out,cap,write,1);}
struct Json {char* p;int error;};
static void ws(struct Json* j){while(*j->p==' '||*j->p=='\n'||*j->p=='\r'||*j->p=='\t')j->p++;}
static int token(struct Json* j,char c){ws(j);if(*j->p!=c){j->error=1;return 0;}j->p++;return 1;}
static void string(struct Json* j,char* out,usize cap){
    usize n=0;if(!token(j,'"')){*out=0;return;}
    while(*j->p&&*j->p!='"'){char c=*j->p++;if(n+1>=cap||c=='\\'||(u8)c<32){j->error=1;break;}out[n++]=c;}
    out[n]=0;token(j,'"');
}
static void key(struct Json* j,const char* name){char s[32];string(j,s,sizeof(s));if(!eq(s,name))j->error=1;token(j,':');}
static u32 number(struct Json* j){ws(j);u32 v=0;int n=0;while(*j->p>='0'&&*j->p<='9'){u32 c=(u32)(*j->p++-'0');if(v>(0xffffffffU-c)/10U){j->error=1;break;}v=v*10+c;n++;}if(!n)j->error=1;return v;}
static int unhex(char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;}
static void hex_read(struct Json* j,u8* p,usize n){char s[65];string(j,s,sizeof(s));if(length(s)!=n*2){j->error=1;return;}for(usize i=0;i<n;i++){int a=unhex(s[2*i]),b=unhex(s[2*i+1]);if(a<0||b<0){j->error=1;return;}p[i]=(u8)((a<<4)|b);}}
static int parse(char* text,struct Database* d){
    clear(d,sizeof(*d));struct Json j={text,0};token(&j,'{');key(&j,"version");u32 version=number(&j);if(version<1||version>3)j.error=1;
    token(&j,',');key(&j,"next_uid");d->next_uid=number(&j);token(&j,',');key(&j,"salt_sequence");d->sequence=number(&j);
    if(version>=2){token(&j,',');key(&j,"used_group_ids");d->used_groups=number(&j);if(d->used_groups>>GROUP_MAX)j.error=1;}
    token(&j,',');key(&j,"groups");token(&j,'[');
    for(int i=0;i<GROUP_MAX;i++){if(i)token(&j,',');string(&j,d->groups[i],32);if(*d->groups[i]&&!valid(d->groups[i]))j.error=1;for(int k=0;k<i;k++)if(*d->groups[i]&&eq(d->groups[k],d->groups[i]))j.error=1;}
    for(int i=0;i<GROUP_MAX;i++)if(*d->groups[i]){if(version==1)d->used_groups|=1U<<i;else if(!(d->used_groups&(1U<<i)))j.error=1;}
    token(&j,']');token(&j,',');key(&j,"users");token(&j,'[');ws(&j);int count=0;
    while(*j.p!=']'&&!j.error){
        if(count>=ACCOUNT_MAX){j.error=1;break;}struct Account* a=&d->users[count++];if(count>1)token(&j,',');token(&j,'{');
        key(&j,"uid");a->uid=number(&j);token(&j,',');key(&j,"name");string(&j,a->name,32);
        token(&j,',');key(&j,"groups");a->groups=number(&j);token(&j,',');key(&j,"locked");a->locked=number(&j);
        if(version>=3){token(&j,',');key(&j,"home");string(&j,a->home,sizeof(a->home));token(&j,',');key(&j,"service");a->service=number(&j);}else home(a->name,a->home);
        token(&j,',');key(&j,"salt");hex_read(&j,a->salt,16);token(&j,',');key(&j,"password_hash");hex_read(&j,a->hash,32);token(&j,'}');ws(&j);
        if(!valid(a->name)||a->uid>=d->next_uid||a->locked>1||(a->groups>>GROUP_MAX))j.error=1;
        char normalized[64];if(users_normalize_path(a->home,normalized,sizeof(normalized))||!eq(normalized,a->home)||length(a->home)<2||a->service>1)j.error=1;
        if(a->service&&(!a->locked||a->groups))j.error=1;
        for(int g=0;g<GROUP_MAX;g++)if((a->groups&(1U<<g))&&!*d->groups[g])j.error=1;
        for(int k=0;k<count-1;k++)if(a->uid==d->users[k].uid||eq(a->name,d->users[k].name))j.error=1;
    }
    token(&j,']');token(&j,'}');ws(&j);if(*j.p||!eq(d->groups[0],"superadmin")||count<2)j.error=1;
    int system=0,root=0;for(int i=0;i<count;i++){struct Account* a=&d->users[i];if(eq(a->name,"_system")&&a->uid==0&&(a->groups&1))system=1;if(eq(a->name,"root")&&a->uid==1&&(a->groups&1))root=1;}
    if(j.error||!system||!root)return -1;
    if(version<3){
        int login=-1;for(int g=1;g<GROUP_MAX;g++)if(eq(d->groups[g],"canlogin"))login=g;
        if(login<0){for(login=1;login<GROUP_MAX&&(d->used_groups&(1U<<login));login++){}if(login==GROUP_MAX)return -1;
            copy(d->groups[login],"canlogin");d->used_groups|=1U<<login;}
        for(int i=0;i<count;i++)if(d->users[i].uid!=0)d->users[i].groups|=1U<<login;
    }
    return 0;
}
struct Writer {char* p;usize n;int error;};
static void put(struct Writer* w,const char* s){while(*s){if(w->n+1>=DB_SIZE){w->error=1;return;}w->p[w->n++]=*s++;}w->p[w->n]=0;}
static void num(struct Writer* w,u32 n){char s[11];int k=0;do{s[k++]=(char)('0'+n%10);n/=10;}while(n);while(k){char t[2]={s[--k],0};put(w,t);}}
static void hex_write(struct Writer* w,const u8* p,usize n){const char* h="0123456789abcdef";for(usize i=0;i<n;i++){char t[3]={h[p[i]>>4],h[p[i]&15],0};put(w,t);}}
static int save_database(const struct Database* source){
    char main_path[1024],backup_path[1024],temp_path[1024];
    if(volume_resolve(DB_PATH,main_path,sizeof(main_path),1)||
       volume_resolve(DB_BACKUP,backup_path,sizeof(backup_path),1)||
       volume_resolve(DB_TEMP,temp_path,sizeof(temp_path),1))return -1;
    char* text=kernel_api_mem_alloc(DB_SIZE);if(!text)return -1;struct Writer w={text,0,0};
    put(&w,"{\n\"version\":3,\n\"next_uid\":");num(&w,source->next_uid);put(&w,",\n\"salt_sequence\":");num(&w,source->sequence);put(&w,",\n\"used_group_ids\":");num(&w,source->used_groups);put(&w,",\n\"groups\":[");
    for(int i=0;i<GROUP_MAX;i++){if(i)put(&w,",");put(&w,"\"");put(&w,source->groups[i]);put(&w,"\"");}put(&w,"],\n\"users\":[\n");int count=0;
    for(int i=0;i<ACCOUNT_MAX;i++)if(*source->users[i].name){const struct Account* a=&source->users[i];if(count++)put(&w,",\n");put(&w,"{\"uid\":");num(&w,a->uid);put(&w,",\"name\":\"");put(&w,a->name);put(&w,"\",\"groups\":");num(&w,a->groups);put(&w,",\"locked\":");num(&w,a->locked);put(&w,",\"home\":\"");put(&w,a->home);put(&w,"\",\"service\":");num(&w,a->service);put(&w,",\"salt\":\"");hex_write(&w,a->salt,16);put(&w,"\",\"password_hash\":\"");hex_write(&w,a->hash,32);put(&w,"\"}");}put(&w,"\n]}\n");
    int rc=-1;users_fs_internal(1);
    if(!w.error&&!fat32_write_file(temp_path,text,w.n)){
        if(fat32_is_file(main_path)){
            if(fat32_is_file(backup_path)&&fat32_delete_file(backup_path))goto done;
            if(fat32_rename(main_path,backup_path)){
                if(!fat32_is_file(main_path)&&fat32_is_file(backup_path))fat32_rename(backup_path,main_path);
                goto done;
            }
        }
        rc=fat32_rename(temp_path,main_path);
        if(rc){
            /* A failed rename can still have installed its destination. */
            if(fat32_is_file(main_path))fat32_delete_file(main_path);
            if(fat32_is_file(backup_path))fat32_rename(backup_path,main_path);
        }
    }
done:if(rc&&fat32_is_file(temp_path))fat32_delete_file(temp_path);
    users_fs_internal(-1);clear(text,DB_SIZE);kernel_api_mem_free(text);return rc;
}
static int save(void){return save_database(&db);}
static int create_home(const char* base){
    char path[128];copy(path,base);
    for(usize i=1;path[i];i++)if(path[i]=='/'){path[i]=0;int rc=!fat32_is_dir(path)&&fat32_mkdir(path);path[i]='/';if(rc)return -1;}
    if(!fat32_is_dir(path)&&fat32_mkdir(path))return -1;usize n=length(path);
    const char* dirs[]={"/desktop","/.AppData","/.AppData/SDOS","/.AppData/SDOS/settings","/.AppData/SDOS/browser"};
    for(usize i=0;i<sizeof(dirs)/sizeof(dirs[0]);i++){copy(path+n,dirs[i]);if(!fat32_is_dir(path)&&fat32_mkdir(path))return -1;}return 0;
}
static int valid_home(const char* path,int except){
    char normalized[64],resolved[1024];usize mount;const char* local;
    if(!terminated(path,64)||path[0]!='/'||users_normalize_path(path,normalized,sizeof(normalized))||!eq(path,normalized))return 0;
    for(usize i=0;path[i];i++)if(path[i]=='"'||(u8)path[i]>=127)return 0;
    if(volume_resolve(path,resolved,sizeof(resolved),1)||volume_is_metadata(resolved)||fat32_path_volume(resolved,&mount,&local)||!local[1]||prefix(local,"/sdos"))return 0;
    for(int i=0;i<ACCOUNT_MAX;i++)if(i!=except&&*db.users[i].name){
        char other[1024];usize v;const char* inner;
        if(volume_resolve(db.users[i].home,other,sizeof(other),1)||fat32_path_volume(other,&v,&inner))return 0;
        if(v==mount&&(prefix(local,inner)||prefix(inner,local)))return 0;
    }
    return 1;
}
static int set_password_in(struct Database* target,int i,const char* password){
    if(target->sequence==0xffffffffU)return USER_LIMIT;
    u32 words[4]={0x53444f53U,target->users[i].uid,++target->sequence,task_ticks()};
    for(int k=0;k<16;k++)target->users[i].salt[k]=(u8)(words[k/4]>>(8*(k%4)));
    password_derive(password,target->users[i].salt,ROUNDS,target->users[i].hash);target->users[i].locked=0;return 0;
}
static int set_password(int i,const char* password){return set_password_in(&db,i,password);}
static int create_account(const char* name,const char* path,int service){
    int login=group("canlogin");
    if(named(name)>=0)return USER_EXISTS;
    if(!valid(name)||!valid_home(path,-1)||(!service&&login<0))return USER_INVALID;
    if(fat32_is_dir(path)||fat32_is_file(path))return USER_EXISTS;
    int i;for(i=0;i<ACCOUNT_MAX&&*db.users[i].name;i++){}if(i==ACCOUNT_MAX)return USER_LIMIT;
    u32 uid;if(volume_next_uid(db.next_uid,&uid)||uid<db.next_uid)return USER_IO_ERROR;
    if(uid>=USER_APP_LAST)return USER_LIMIT;
    if(create_home(path)||volume_protect_home_path(path,uid))return USER_IO_ERROR;
    db.users[i]=(struct Account){.uid=uid,.locked=1,.service=(u32)service,.groups=service?0:1U<<login};
    copy(db.users[i].name,name);copy(db.users[i].home,path);db.next_uid=uid+1;return 0;
}
static int authenticate(int i,const char* password){
    int login=group("canlogin");
    if(i<0||login<0||db.users[i].locked||db.users[i].service||!(db.users[i].groups&(1U<<login)))return USER_DENIED;
    u8 hash[32];password_derive(password,db.users[i].salt,ROUNDS,hash);u8 different=0;
    for(int k=0;k<32;k++)different|=hash[k]^db.users[i].hash[k];clear(hash,sizeof(hash));
    return different?USER_DENIED:0;
}
static int setup(const struct UserSetupRequest* input){
    if(!input||input->size!=sizeof(*input))return USER_INVALID;
    struct UserSetupRequest r=*input;int rc=USER_DENIED,root=named("root");
    if(!admin()||root<0||!db.users[root].locked)goto done;
    if(!terminated(r.name,sizeof(r.name))||!valid(r.name)||r.name[0]=='_'||eq(r.name,"root")||
       !terminated(r.password,sizeof(r.password))||!*r.password||!terminated(r.root_password,sizeof(r.root_password))||!*r.root_password){rc=USER_INVALID;goto done;}
    struct Database* old=kernel_api_mem_alloc(sizeof(db));if(!old){rc=USER_LIMIT;goto done;}*old=db;
    char path[64];home(r.name,path);rc=create_account(r.name,path,0);
    if(!rc)rc=set_password(named(r.name),r.password);
    if(!rc)rc=set_password(root,r.root_password);
    if(!rc)rc=save()?USER_IO_ERROR:0;
    if(rc)db=*old;clear(old,sizeof(*old));kernel_api_mem_free(old);
done:clear(&r,sizeof(r));return rc;
}
enum SetupPathKind { SETUP_HOME_DIR, SETUP_POLICY_DIR, SETUP_POLICY_FILE };
struct SetupPath {
    struct SetupPath *next,*previous;
    int kind,owner,attempted;
    char path[1024];
};
struct SetupTransaction {
    struct UserSetupBatch request;
    struct Database next;
    struct SetupPath *first,*last,*policy[USER_SETUP_MAX_ACCOUNTS];
    int slots[USER_SETUP_MAX_ACCOUNTS],keep_policy[USER_SETUP_MAX_ACCOUNTS];
    char homes[USER_SETUP_MAX_ACCOUNTS][1024];
    char scratch[2][1024];
};
static int setup_join(char* out,const char* base,const char* suffix){
    usize n=length(base);if(n==1&&base[0]=='/')n=0;
    if(n+length(suffix)>=1024)return USER_INVALID;
    for(usize i=0;i<n;i++)out[i]=base[i];copy(out+n,suffix);return 0;
}
static int setup_track(struct SetupTransaction* t,const char* path,int kind,int owner){
    for(struct SetupPath* p=t->first;p;p=p->next)if(eq(p->path,path))
        return kind==SETUP_POLICY_DIR&&p->kind==kind?0:USER_EXISTS;
    u32 errors=fat32_read_errors();
    int exists=fat32_is_dir(path)||fat32_is_file(path);
    if(errors!=fat32_read_errors())return USER_IO_ERROR;
    if(exists)return USER_EXISTS;
    struct SetupPath* p=kernel_api_mem_alloc(sizeof(*p));if(!p)return USER_LIMIT;
    clear(p,sizeof(*p));copy(p->path,path);p->kind=kind;p->owner=owner;p->previous=t->last;
    if(t->last)t->last->next=p;else t->first=p;t->last=p;
    if(kind==SETUP_POLICY_FILE)t->policy[owner]=p;
    return 0;
}
/* Match volume_protect_home_path's two on-disk ACL layouts. Record only absent
   paths: rollback must never delete an existing home, ACL, or parent directory. */
static int setup_plan_policy(struct SetupTransaction* t,int owner,u32 uid){
    char *modern=t->scratch[0],*legacy=t->scratch[1];
    struct FsMountInfo mount;usize volume;const char* local;
    if(fat32_path_volume(t->homes[owner],&volume,&local)||!fat32_get_mount_info(volume,&mount))return USER_IO_ERROR;
    if(setup_join(modern,mount.mount_path,"/__sdos_vol__")||setup_join(legacy,mount.mount_path,"/sdos_vol"))return USER_INVALID;
    u32 errors=fat32_read_errors();int a=fat32_is_dir(modern),b=fat32_is_dir(legacy);
    if(a==b||fat32_is_file(modern)||fat32_is_file(legacy)||errors!=fat32_read_errors())return USER_IO_ERROR;
    if(b){
        char digits[11];int n=0;do{digits[n++]=(char)('0'+uid%10);uid/=10;}while(uid);
        if(setup_join(modern,legacy,"/perms/user-"))return USER_INVALID;
        usize at=length(modern);if(at+(usize)n+5>=1024)return USER_INVALID;
        while(n)modern[at++]=digits[--n];copy(modern+at,".json");
    }else{
        if(setup_join(legacy,modern,"/perms")||setup_join(modern,legacy,local)||setup_join(legacy,modern,"/.json"))return USER_INVALID;
        copy(modern,legacy);
    }
    for(usize i=1;modern[i];i++)if(modern[i]=='/'){
        modern[i]=0;errors=fat32_read_errors();int exists=fat32_is_dir(modern);
        int rc=errors!=fat32_read_errors()?USER_IO_ERROR:exists?0:setup_track(t,modern,SETUP_POLICY_DIR,owner);
        modern[i]='/';if(rc)return rc;
    }
    return setup_track(t,modern,SETUP_POLICY_FILE,owner);
}
static int setup_plan(struct SetupTransaction* t){
    struct UserSetupBatch* r=&t->request;
    if(r->size!=sizeof(*r)||!r->count||r->count>USER_SETUP_MAX_ACCOUNTS||
       !terminated(r->root_password,sizeof(r->root_password))||!*r->root_password)return USER_INVALID;
    int login=group("canlogin"),free_slots=0;
    if(login<0)return USER_INVALID;
    for(int i=0;i<ACCOUNT_MAX;i++)if(!*db.users[i].name)free_slots++;
    if((u32)free_slots<r->count||db.sequence>0xffffffffU-r->count-1U)return USER_LIMIT;
    for(u32 n=0;n<r->count;n++){
        struct UserSetupAccount* account=&r->accounts[n];
        if(!terminated(account->username,sizeof(account->username))||!valid(account->username)||
           account->username[0]=='_'||eq(account->username,"root")||
           !terminated(account->password,sizeof(account->password))||!*account->password)return USER_INVALID;
        if(named(account->username)>=0)return USER_EXISTS;
        for(u32 k=0;k<n;k++)if(eq(account->username,r->accounts[k].username))return USER_EXISTS;
    }
    t->next=db;
    for(u32 n=0;n<r->count;n++){
        int slot=0;while(*t->next.users[slot].name)slot++;t->slots[n]=slot;
        struct Account* account=&t->next.users[slot];
        home(r->accounts[n].username,account->home);
        if(!valid_home(account->home,-1))return USER_INVALID;
        if(volume_resolve(account->home,t->homes[n],sizeof(t->homes[n]),1)||
           volume_resolve(account->home,t->scratch[0],sizeof(t->scratch[0]),0))return USER_IO_ERROR;
        if(!eq(t->homes[n],t->scratch[0]))return USER_EXISTS;
        usize mount;const char* local;
        if(fat32_path_volume(t->homes[n],&mount,&local))return USER_IO_ERROR;
        for(u32 k=0;k<n;k++){
            usize other;const char* inner;
            if(fat32_path_volume(t->homes[k],&other,&inner))return USER_IO_ERROR;
            if(mount==other&&(prefix(local,inner)||prefix(inner,local)))return USER_INVALID;
        }
        copy(t->scratch[0],t->homes[n]);usize end=length(t->scratch[0]);
        while(end>1&&t->scratch[0][end-1]!='/')end--;
        t->scratch[0][end>1?end-1:1]=0;
        u32 errors=fat32_read_errors();
        if(!fat32_is_dir(t->scratch[0])||errors!=fat32_read_errors())return USER_IO_ERROR;
        u32 uid;if(volume_next_uid(t->next.next_uid,&uid)||uid<t->next.next_uid)return USER_IO_ERROR;
        if(uid>=USER_APP_LAST)return USER_LIMIT;
        account->uid=uid;account->groups=1U<<login;account->locked=1;
        copy(account->name,r->accounts[n].username);t->next.next_uid=uid+1;
        const char* dirs[]={"","/desktop","/.AppData","/.AppData/SDOS","/.AppData/SDOS/settings","/.AppData/SDOS/browser"};
        for(usize k=0;k<sizeof(dirs)/sizeof(*dirs);k++){
            int rc=setup_join(t->scratch[0],t->homes[n],dirs[k]);
            if(!rc)rc=setup_track(t,t->scratch[0],SETUP_HOME_DIR,(int)n);
            if(rc)return rc;
        }
        users_fs_internal(1);int rc=setup_plan_policy(t,(int)n,uid);users_fs_internal(-1);if(rc)return rc;
    }
    return 0;
}
static void setup_rollback(struct SetupTransaction* t){
    /* Empty-directory removal only. If a home cannot be removed, retain its
       ACL (and reserved UID), rather than exposing somebody else's new data. */
    for(struct SetupPath* p=t->last;p;p=p->previous)if(p->attempted&&p->kind==SETUP_HOME_DIR){
        u32 errors=fat32_read_errors();
        if(fat32_is_dir(p->path)&&fat32_rmdir(p->path)&&fat32_is_dir(p->path))t->keep_policy[p->owner]=1;
        if(errors!=fat32_read_errors())t->keep_policy[p->owner]=1;
    }
    for(struct SetupPath* p=t->last;p;p=p->previous)if(p->attempted&&p->kind==SETUP_POLICY_FILE&&!t->keep_policy[p->owner]){
        if(fat32_is_file(p->path))(void)fat32_delete_file(p->path);
        volume_note_write(p->path);
    }
    for(struct SetupPath* p=t->last;p;p=p->previous)if(p->attempted&&p->kind==SETUP_POLICY_DIR){
        if(fat32_is_dir(p->path))(void)fat32_rmdir(p->path);
        volume_note_write(p->path);
    }
}
static int setup_batch(const struct UserSetupBatch* input){
    int root=named("root"),rc=USER_DENIED;
    if(!admin()||root<0||!db.users[root].locked)return rc;
    if(!input||input->size!=sizeof(*input))return USER_INVALID;
    struct SetupTransaction* t=kernel_api_mem_alloc(sizeof(*t));if(!t)return USER_LIMIT;
    clear(t,sizeof(*t));t->request=*input;
    u32 errors=fat32_read_errors();rc=setup_plan(t);
    if(errors!=fat32_read_errors())rc=USER_IO_ERROR;
    if(rc)goto done;
    for(u32 i=0;i<t->request.count;i++){
        rc=set_password_in(&t->next,t->slots[i],t->request.accounts[i].password);
        clear(t->request.accounts[i].password,sizeof(t->request.accounts[i].password));if(rc)goto done;
    }
    rc=set_password_in(&t->next,root,t->request.root_password);
    clear(t->request.root_password,sizeof(t->request.root_password));if(rc)goto done;
    /* Hashing yields: recheck the complete plan before the first mutation. */
    for(u32 i=0;i<t->request.count;i++){
        if(volume_resolve(t->next.users[t->slots[i]].home,t->scratch[0],1024,1)||!eq(t->scratch[0],t->homes[i])){rc=USER_IO_ERROR;goto done;}
    }
    for(struct SetupPath* p=t->first;p;p=p->next){
        errors=fat32_read_errors();users_fs_internal(1);
        int exists=fat32_is_dir(p->path)||fat32_is_file(p->path);users_fs_internal(-1);
        if(errors!=fat32_read_errors()){rc=USER_IO_ERROR;goto done;}
        if(exists){rc=USER_EXISTS;goto done;}
    }
    users_fs_internal(1);
    for(struct SetupPath* p=t->first;p;p=p->next)if(p->kind!=SETUP_POLICY_FILE){
        errors=fat32_read_errors();int exists=fat32_is_dir(p->path)||fat32_is_file(p->path);
        if(exists||errors!=fat32_read_errors()){rc=USER_IO_ERROR;goto rollback;}
        p->attempted=1;
        if(fat32_mkdir(p->path)){rc=USER_IO_ERROR;goto rollback;}
        if(p->kind==SETUP_POLICY_DIR)volume_note_write(p->path);
    }
    for(u32 i=0;i<t->request.count;i++){
        t->policy[i]->attempted=1;
        if(volume_protect_home_path(t->homes[i],t->next.users[t->slots[i]].uid)){rc=USER_IO_ERROR;goto rollback;}
    }
    if(save_database(&t->next)){rc=USER_IO_ERROR;goto rollback;}
    db=t->next;users_fs_internal(-1);rc=0;goto done;
rollback:
    setup_rollback(t);users_fs_internal(-1);
done:
    for(struct SetupPath* p=t->first;p;){struct SetupPath* next=p->next;clear(p,sizeof(*p));kernel_api_mem_free(p);p=next;}
    clear(t,sizeof(*t));kernel_api_mem_free(t);return rc;
}
int users_init(void){
    if(recovery_mode)return -1;
    if(ready)return 0;
    hide_database();
    init_failure="User volume/metadata initialization failed.";
    if(volume_init())return -1;storage_ready=1;
    init_failure="Not enough memory to initialize the user database.";
    char* text=kernel_api_mem_alloc(DB_SIZE);if(!text)return -1;
    init_failure="User database lookup failed (storage I/O or metadata error).";
    u32 read_errors=fat32_read_errors();
    const char* path=fat32_is_file(DB_PATH)?DB_PATH:fat32_is_file(DB_BACKUP)?DB_BACKUP:0;int rc=-1;
    /* A transient lookup failure must never look like a fresh installation. */
    if(fat32_read_errors()!=read_errors){kernel_api_mem_free(text);return -1;}
    if(path){
        usize n=0,size=0;
        init_failure="User database size could not be read.";
        if(!fat32_get_file_size(path,&size)){
            init_failure="User database exceeds the supported size.";
            if(size<DB_SIZE){
                init_failure="User database contents could not be read.";
                if(!fat32_read_file(path,text,DB_SIZE-1,&n)){
                    text[n]=0;init_failure="User database format/validation failed.";
                    rc=parse(text,&db);
                }
            }
        }
    }
    else {
        clear(&db,sizeof(db));db.next_uid=2;db.used_groups=3;copy(db.groups[0],"superadmin");copy(db.groups[1],"canlogin");
        copy(db.users[0].name,"_system");db.users[0].groups=1;db.users[0].locked=1;
        copy(db.users[1].name,"root");db.users[1].uid=1;db.users[1].groups=3;db.users[1].locked=1;
        home("_system",db.users[0].home);home("root",db.users[1].home);
        init_failure="Initial user directories could not be created (write or permission error).";
        if((fat32_is_dir("/home")||!fat32_mkdir("/home"))&&!create_home(db.users[0].home)&&!create_home(db.users[1].home)){
            init_failure="Initial user database could not be saved.";rc=save();
        }
    }
    clear(text,DB_SIZE);kernel_api_mem_free(text);if(rc)return -1;
    init_failure="Required system users/groups are invalid.";
    if(group("canlogin")<0||!eq(db.users[named("_system")].home,"/home/_system"))return -1;
    for(int i=0;i<ACCOUNT_MAX;i++)if(*db.users[i].name){
        init_failure="User home path validation failed.";
        if(!valid_home(db.users[i].home,i))return -1;
        init_failure="User home permissions could not be loaded or saved.";
        if(volume_protect_home_path(db.users[i].home,db.users[i].uid))return -1;
    }
    ready=1;init_failure=0;return 0;
}
int users_control(u32 op,const struct UserRequest* request,struct UserInfo* out,usize size){
    if(!ready)return USER_IO_ERROR;
    if(recovery_mode&&op!=USER_CURRENT&&op!=USER_LIST&&op!=USER_PROCESS&&op!=USER_GROUP_LIST)return USER_IO_ERROR;
    if(app_current()&&op!=USER_CURRENT&&op!=USER_PROCESS&&op!=USER_GROUP_LIST&&op!=USER_APP_LIST&&op!=USER_APP_MODE)return USER_DENIED;
    if(op>=USER_APP_CREATE&&op<=USER_APP_RIGHTS){
        if(op==USER_APP_MODE||op==USER_APP_LIST)return app_control(op,request,out,size);
        if(busy)return USER_BUSY;busy=1;int rc=app_control(op,request,out,size);busy=0;return rc;
    }
    if(op==USER_SETUP_BATCH){if(busy)return USER_BUSY;busy=1;int rc=setup_batch((const struct UserSetupBatch*)request);busy=0;return rc;}
    if(op==USER_SETUP){if(busy)return USER_BUSY;busy=1;int rc=setup((const struct UserSetupRequest*)request);busy=0;return rc;}
    if(op==USER_RUN_AS){
        const struct UserLaunchRequest* r=(const struct UserLaunchRequest*)request;
        if(!admin())return USER_DENIED;
        if(busy)return USER_BUSY;
        if(!r||r->size!=sizeof(*r)||!out||size<sizeof(struct UserLaunchResult)||!terminated(r->path,sizeof(r->path))||r->path[0]!='/'||!terminated(r->args,sizeof(r->args))||!users_uid_exists(r->uid))return USER_INVALID;
        struct UserLaunchResult* result=(struct UserLaunchResult*)out;*result=(struct UserLaunchResult){sizeof(*result),-1,r->uid};
        int pid=users_spawn_as(r->path,r->args,r->uid);if(pid<0)return USER_IO_ERROR;result->pid=pid;return 0;
    }
    struct UserRequest r={0};if(request)r=*request;
    if(!terminated(r.name,32)||!terminated(r.group,32)||!terminated(r.password,128))return USER_INVALID;
    if(op==USER_CURRENT||op==USER_LIST||op==USER_PROCESS||op==USER_GROUP_LIST){
        if(!out||size<sizeof(*out))return USER_INVALID;
        int i=uid_index(task_uid(task_current()));struct AppUser* app=op==USER_CURRENT?app_current():0;
        if(op==USER_LIST){i=-1;for(int k=0;k<ACCOUNT_MAX;k++)if(*db.users[k].name&&r.index--==0){i=k;break;}}
        if(op==USER_PROCESS){int t=users_task_for_pid(r.pid);i=t<0?-1:uid_index(task_uid(t));if(t>=0)app=app_user(task_uid(t));}
        if(op==USER_GROUP_LIST){if(r.index>=GROUP_MAX||!*db.groups[r.index])return USER_NOT_FOUND;clear(out,sizeof(*out));out->uid=r.index;copy(out->name,db.groups[r.index]);return 0;}
        if(app){app_info(app,out);return 0;}
        if(i<0)return USER_NOT_FOUND;info(i,out);return 0;
    }
    if(busy)return USER_BUSY;busy=1;int rc=USER_DENIED,is_admin=admin(),i=named(r.name);
    struct Database* old=0;
    if(op==USER_AUTHENTICATE){
        if(!out||size<sizeof(*out)){rc=USER_INVALID;goto done;}
        clear(out,sizeof(*out));rc=authenticate(i,r.password);if(!rc)info(i,out);goto done;
    }
    if(op==USER_LOGIN){
        if(i<0){rc=USER_NOT_FOUND;goto done;}
        u32 caller=task_uid(task_current());int match=is_admin||!authenticate(i,r.password);
        if(!match)goto done;
        int parent=login_parent();task_set_uid(task_current(),db.users[i].uid);
        if(parent>0&&task_uid(parent)==caller)task_set_uid(parent,db.users[i].uid);
        rc=0;goto done;
    }
    if(op==USER_RESETPASSWD){if(i<0){rc=USER_NOT_FOUND;goto done;}if(!is_admin&&db.users[i].uid!=task_uid(task_current()))goto done;if(!*r.password||db.users[i].service){rc=USER_INVALID;goto done;}}
    else if(!is_admin)goto done;
    old=kernel_api_mem_alloc(sizeof(db));if(!old){rc=USER_LIMIT;goto done;}*old=db;
    if(op==USER_CREATE){
        char h[64];home(r.name,h);rc=create_account(r.name,h,0);if(rc)goto done;
    }else if(op==USER_SET_HOME||op==USER_CREATE_SERVICE){
        const struct UserHomeRequest* h=(const struct UserHomeRequest*)request;
        if(!h||h->size!=sizeof(*h)||!terminated(h->home,sizeof(h->home))){rc=USER_INVALID;goto done;}
        if(op==USER_CREATE_SERVICE){
            if(i>=0){rc=db.users[i].service&&db.users[i].locked&&!db.users[i].groups&&eq(db.users[i].home,h->home)?0:USER_EXISTS;goto done;}
            rc=create_account(r.name,h->home,1);if(rc)goto done;
        }else{
            if(i<0){rc=USER_NOT_FOUND;goto done;}if(!db.users[i].uid||!valid_home(h->home,i)){rc=USER_INVALID;goto done;}
            if(eq(db.users[i].home,h->home)){rc=0;goto done;}
            if(fat32_is_file(h->home)||fat32_is_dir(h->home)){rc=USER_EXISTS;goto done;}
            if(create_home(h->home)||volume_protect_home_path(h->home,db.users[i].uid)){rc=USER_IO_ERROR;goto done;}
            copy(db.users[i].home,h->home);
        }
    }else if(op==USER_DELETE){
        if(i<0){rc=USER_NOT_FOUND;goto done;}if(db.users[i].uid<2)goto done;
        for(int t=0;t<task_capacity();t++)if(task_live(t)&&task_uid(t)==db.users[i].uid){rc=USER_BUSY;goto done;}
        if(app_owner_leaves(db.users[i].uid)){rc=USER_BUSY;goto done;}clear(&db.users[i],sizeof(db.users[i]));
    }else if(op==USER_RESETPASSWD){
        rc=set_password(i,r.password);if(rc)goto done;
    }else if(op==USER_GROUP_ADD||op==USER_GROUP_REMOVE){
        if(!valid(r.group)){rc=USER_INVALID;goto done;}int g=group(r.group);
        if(*r.name){if(i<0||g<0){rc=USER_NOT_FOUND;goto done;}if(db.users[i].service)goto done;if(op==USER_GROUP_REMOVE&&g==0&&db.users[i].uid<2)goto done;
            if(op==USER_GROUP_ADD)db.users[i].groups|=1U<<g;else db.users[i].groups&=~(1U<<g);
        }else if(op==USER_GROUP_ADD){if(g>=0){rc=USER_EXISTS;goto done;}for(g=1;g<GROUP_MAX&&(db.used_groups&(1U<<g));g++){}if(g==GROUP_MAX){rc=USER_LIMIT;goto done;}db.used_groups|=1U<<g;copy(db.groups[g],r.group);}
        else {if(g<0){rc=USER_NOT_FOUND;goto done;}if(g==0||eq(r.group,"canlogin"))goto done;db.groups[g][0]=0;for(int k=0;k<ACCOUNT_MAX;k++)db.users[k].groups&=~(1U<<g);app_groups_forget(1U<<g);}
    }else {rc=USER_INVALID;goto done;}
    rc=save()?USER_IO_ERROR:0;
done:
    if(old){if(rc)db=*old;clear(old,sizeof(*old));kernel_api_mem_free(old);}clear(&r,sizeof(r));busy=0;return rc;
}
