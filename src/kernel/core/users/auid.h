/* App users (users_api.h), and what programs may run. Included by users.c. */
struct AppUser {
    struct AppUser* next;
    u32 auid,owner,groups,rights;           /* rights: USER_RIGHT_ bits */
    char name[32],home[256];                /* home and grants: resolved paths */
    struct UserAppGrant grants[USER_APP_GRANTS];
};
static struct AppUser* app_users;
static u32 app_next=USER_APP_FIRST;
static int app_mode;

static struct AppUser* app_user(u32 uid){
    if(uid<USER_APP_LAST||uid>USER_APP_FIRST)return 0;
    struct AppUser* a=app_users;while(a&&a->auid!=uid)a=a->next;return a;
}
static struct AppUser* app_current(void){return app_users?app_user(task_uid(task_current())):0;}
u32 users_owner(u32 uid){struct AppUser* a=app_user(uid);return a?a->owner:uid;}

/* Both are resolved paths. The same folder can have two of them (/home and /data/home). */
static int inside(const char* path,const char* folder){
    usize v,w;const char *p,*q;
    if(fat32_path_volume(path,&v,&p)||fat32_path_volume(folder,&w,&q))return prefix(path,folder);
    return v==w&&((q[0]=='/'&&!q[1])||prefix(p,q));
}
static int inside_home(const char* path){
    for(int i=0;i<ACCOUNT_MAX;i++)if(*db.users[i].name){
        char folder[1024];
        if(volume_resolve_system(db.users[i].home,folder,sizeof(folder))||inside(path,folder))return 1;
    }
    return 0;
}
static const struct UserAppGrant* app_grant(const struct AppUser* a,const char* path){
    const struct UserAppGrant* best=0;usize longest=0;
    for(int i=0;i<USER_APP_GRANTS;i++){
        const struct UserAppGrant* g=&a->grants[i];usize n=length(g->path);
        if(n>longest&&inside(path,g->path)){best=g;longest=n;}
    }
    return best;
}
/* With ACCESS_ALL_FILES: what its owner may, but never as an administrator, or the app could replace
   the system. So on the drives of SDOS it is like somebody without that right, on others an
   administrator's app may do everything. The home of _system has the passwords. 1: look further. */
static int app_all_files(const struct AppUser* a,const char* path,int write){
    int owner=uid_index(a->owner),system=named("_system");char folder[1024];
    if(owner<0||!users_right(USER_RIGHT_ALL_FILES))return 1;
    if(fs_dispatch_path(path))return 0;                     /* its own check comes after this */
    usize v,w;const char* p;if(fat32_path_volume(path,&v,&p))return 1;
    int own=v==0||(!fat32_path_volume("/data",&w,&p)&&v==w);
    if(!own&&(db.users[owner].groups&1U))return volume_is_metadata(path)?-1:0;
    if(system<0||volume_resolve_system(db.users[system].home,folder,sizeof(folder))||inside(path,folder))return 1;
    return person_check(path,a->owner,db.users[owner].groups&~1U,write)?1:0;
}
/* 0: allowed. Its own folders, as far as its owner may (the folder can be a link that the owner made);
   what a group rule gives it; to read also /SDOS and, to find
   the way to its folders, the names above them, but never in a person's home. */
static int app_access(const struct AppUser* a,const char* path,int write){
    const struct UserAppGrant* g=app_grant(a,path);
    if(g){
        int owner=uid_index(a->owner);
        if(owner<0||(write&&(!g->write||inside(g->path,path))))return -1;
        return volume_check(path,a->owner,db.users[owner].groups,write);
    }
    if(right_device(path))return write?-1:0;                /* each file there looks at the rights itself */
    if(a->rights&USER_RIGHT_ALL_FILES){int all=app_all_files(a,path,write);if(all<=0)return all;}
    if(inside_home(path))return -1;
    if(volume_group_right(path,a->groups,write))return 0;
    if(write)return -1;
    char folder[1024];
    if(!volume_resolve_system("/SDOS",folder,sizeof(folder))&&inside(path,folder))
        return volume_check(path,0xffffffffU,a->groups&~1U,0);
    for(int i=0;i<USER_APP_GRANTS;i++)if(*a->grants[i].path&&inside(a->grants[i].path,path))return 0;
    return path[1]?-1:0;
}
int users_app_access(const char* path,int write){
    struct AppUser* a=app_current();return a?app_access(a,path,write):1;
}
int users_app_link(const char* path){
    struct AppUser* a=app_current();return !a?1:inside_home(path)?app_access(a,path,0):0;
}

static int app_folder(const char* path,char out[256]){
    char resolved[1024];
    if(path[0]!='/'||volume_resolve(path,resolved,sizeof(resolved),1)||volume_is_metadata(resolved)||
       !resolved[1]||length(resolved)>=256||!fat32_is_dir(resolved))return -1;
    copy(out,resolved);return 0;
}
static int app_create(const struct UserAppRequest* in,struct UserAppRequest* out){
    if(!terminated(in->name,sizeof(in->name))||!valid(in->name)||!terminated(in->home,sizeof(in->home))||uid_index(in->owner)<0)return USER_INVALID;
    if(app_next<USER_APP_LAST)return USER_LIMIT;
    struct AppUser* a=kernel_api_mem_alloc(sizeof(*a));if(!a)return USER_LIMIT;
    clear(a,sizeof(*a));int rc=app_folder(in->home,a->home)?USER_INVALID:0;
    for(int i=0;i<USER_APP_GRANTS&&!rc;i++){
        if(!terminated(in->grants[i].path,sizeof(in->grants[i].path)))rc=USER_INVALID;
        else if(*in->grants[i].path){
            if(app_folder(in->grants[i].path,a->grants[i].path))rc=USER_INVALID;
            a->grants[i].write=in->grants[i].write!=0;
        }
    }
    if(rc){kernel_api_mem_free(a);return rc;}
    copy(a->name,in->name);a->owner=in->owner;a->auid=app_next--;a->next=app_users;app_users=a;
    out->auid=a->auid;return 0;
}
static int uid_busy(u32 uid){for(int t=0;t<task_capacity();t++)if(task_live(t)&&task_uid(t)==uid)return 1;return 0;}
static int app_delete(u32 auid){
    struct AppUser** at=&app_users;while(*at&&(*at)->auid!=auid)at=&(*at)->next;
    struct AppUser* a=*at;if(!a)return USER_NOT_FOUND;if(uid_busy(auid))return USER_BUSY;
    *at=a->next;kernel_api_mem_free(a);return 0;
}
/* A person's account goes: 1 if one of its apps still runs, else they go too. */
static int app_owner_leaves(u32 owner){
    for(struct AppUser* a=app_users;a;a=a->next)if(a->owner==owner&&uid_busy(a->auid))return 1;
    for(struct AppUser** at=&app_users;*at;){struct AppUser* a=*at;if(a->owner!=owner){at=&a->next;continue;}*at=a->next;kernel_api_mem_free(a);}
    return 0;
}
static void app_groups_forget(u32 bit){for(struct AppUser* a=app_users;a;a=a->next)a->groups&=~bit;}
static int app_list(const struct UserAppRequest* in,struct UserAppRequest* out){
    u32 uid=task_uid(task_current()),wanted=in->index,index=wanted;int all=admin();
    for(struct AppUser* a=app_users;a;a=a->next)if((all||a->owner==uid||a->auid==uid)&&!index--){
        clear(out,sizeof(*out));out->size=sizeof(*out);out->index=wanted;out->auid=a->auid;out->owner=a->owner;
        copy(out->name,a->name);copy(out->home,a->home);
        for(int i=0;i<USER_APP_GRANTS;i++)out->grants[i]=a->grants[i];
        return 0;
    }
    return USER_NOT_FOUND;
}
/* Its owner starts a program of the app: only from a folder the app cannot change. */
static int app_run(const struct UserAppRequest* in,struct UserAppRequest* out){
    char normalized[1024],resolved[1024];u32 auid=in->auid;
    if(!terminated(in->path,sizeof(in->path))||in->path[0]!='/'||!terminated(in->args,sizeof(in->args)))return USER_INVALID;
    if(users_normalize_path(in->path,normalized,sizeof(normalized))||volume_resolve(normalized,resolved,sizeof(resolved),1))return USER_INVALID;
    struct AppUser* a=app_user(auid);if(!a)return USER_NOT_FOUND;
    if(!admin()&&a->owner!=task_uid(task_current()))return USER_DENIED;
    const struct UserAppGrant* g=app_grant(a,resolved);if(!g||g->write)return USER_DENIED;
    int pid=users_spawn_app(resolved,in->args,auid);if(pid<0)return USER_IO_ERROR;
    out->pid=pid;return 0;
}
static int app_group(const struct UserAppRequest* in,int add){
    struct AppUser* a=app_user(in->auid);int g=terminated(in->group,32)?group(in->group):-1;
    if(!a||g<0)return USER_NOT_FOUND;
    if(!g)return USER_DENIED;               /* never superadmin */
    if(add)a->groups|=1U<<g;else a->groups&=~(1U<<g);
    return 0;
}
static void app_info(const struct AppUser* a,struct UserInfo* out){
    clear(out,sizeof(*out));out->uid=a->auid;out->locked=1;copy(out->name,a->name);
    copy(out->home,length(a->home)<sizeof(out->home)?a->home:"~");
    for(int g=0;g<GROUP_MAX;g++)if(a->groups&(1U<<g)){usize n=length(out->groups);if(n)out->groups[n++]=' ';copy(out->groups+n,db.groups[g]);}
}

/* ---- rights ---- */
int users_right(u32 bit){
    if(!ready||recovery_mode)return 1;
    u32 uid=task_uid(task_current());int i=uid_index(uid);
    if(i<0){struct AppUser* a=app_user(uid);if(!a||!(a->rights&bit))return 0;i=uid_index(a->owner);if(i<0)return 0;}
    return (db.users[i].groups&1U)||volume_device_right(bit,db.users[i].uid,db.users[i].groups);
}
/* The programs of others: that they run, and which of /SDOS, but not more. */
void users_hide_process(struct ProcessInfo* p,int all){
    int task=users_task_for_pid(p->pid);const char* rest;
    if(task>=0&&task_uid(task)==task_uid(task_current()))return;
    if(!all){if(task<0||!users_can_control(task))p->args[0]=0;return;}
    rest=right_below(p->path,"/sdos");p->args[0]=0;if(!rest)p->path[0]=0;
}

/* ---- what may run ---- */
static int in_folders(const char* path,const char* const* folders){
    char folder[1024];
    for(;*folders;folders++)if(!volume_resolve_system(*folders,folder,sizeof(folder))&&inside(path,folder))return 1;
    return 0;
}
int users_run_allowed(const char* path,int ring0){
    /* The AppOS mode: only these folders, for everybody. */
    static const char* const programs[]={"/SDOS","/data/programs","/data/_system","/data/root","/home/_system","/home/root",USER_APP_FOLDER,0};
    static const char* const drivers[]={"/SDOS","/data/programs","/home/_system","/home/root",0};
    static const char* const system[]={"/SDOS",0};
    u32 uid,groups;char resolved[1024];
    if(!ready||recovery_mode||users_fs_is_internal())return 1;
    if(!users_identity(&uid,&groups)||users_fs_prepare(path,resolved,sizeof(resolved),0))return 0;
    if(app_mode&&!in_folders(resolved,ring0?drivers:programs))return 0;
    if(!ring0||(groups&1U))return 1;
    if(app_user(uid)&&!in_folders(resolved,system))return 0;
    return volume_ring0(resolved,uid,groups);
}
static int app_control(u32 op,const void* request,void* out,usize size){
    struct AppUser* self=app_current();
    if(op==USER_APP_MODE){
        const struct UserAppModeRequest* r=request;struct UserAppModeRequest* o=out;
        if(!r||r->size!=sizeof(*r)||!terminated(r->path,sizeof(r->path))||(o&&size<sizeof(*o)))return USER_INVALID;
        if(r->on){if(!admin())return USER_DENIED;app_mode=1;}
        if(o){int allowed=!*r->path||users_run_allowed(r->path,r->ring0!=0);o->size=sizeof(*o);o->on=(u32)app_mode;o->allowed=(u32)allowed;}
        return 0;
    }
    if(op==USER_PERMISSION_GET||op==USER_PERMISSION_SET){
        if(!request||((const struct UserPermissionRequest*)request)->size!=sizeof(struct UserPermissionRequest))return USER_INVALID;
        struct UserPermissionRequest r=*(const struct UserPermissionRequest*)request;
        if(!admin())return USER_DENIED;
        if(!terminated(r.path,sizeof(r.path))||r.path[0]!='/')return USER_INVALID;
        if(op==USER_PERMISSION_SET)return volume_rule_set(&r);
        if(!out||size<sizeof(r))return USER_INVALID;
        int rc=volume_rule_get(&r);if(!rc)*(struct UserPermissionRequest*)out=r;return rc;
    }
    if(op==USER_RUN_ON){
        const struct UserLaunchOnRequest* r=request;struct UserLaunchResult* o=out;
        if(!admin())return USER_DENIED;
        if(!r||r->size!=sizeof(*r)||!o||size<sizeof(*o)||!terminated(r->path,sizeof(r->path))||r->path[0]!='/'||!terminated(r->args,sizeof(r->args))||!users_uid_exists(r->uid))return USER_INVALID;
        int task=users_task_for_pid(r->pid);if(task<0)return USER_NOT_FOUND;
        u32 uid=r->uid;int pid=users_spawn_on(r->path,r->args,uid,task);
        *o=(struct UserLaunchResult){sizeof(*o),pid,uid};return pid<0?USER_IO_ERROR:0;
    }
    const struct UserAppRequest* r=request;struct UserAppRequest* o=out;
    if(!r||r->size!=sizeof(*r)||!o||size<sizeof(*o))return USER_INVALID;
    if(op==USER_APP_LIST)return app_list(r,o);
    if(self)return USER_DENIED;
    if(op==USER_APP_RUN)return app_run(r,o);
    if(!admin())return USER_DENIED;
    if(op==USER_APP_CREATE)return app_create(r,o);
    if(op==USER_APP_DELETE)return app_delete(r->auid);
    if(op==USER_APP_RIGHTS){struct AppUser* a=app_user(r->auid);if(!a)return USER_NOT_FOUND;a->rights=r->index;return 0;}
    return app_group(r,op==USER_APP_GROUP_ADD);
}
