#ifndef SDOS_SERVER_COMMON_H
#define SDOS_SERVER_COMMON_H
/* Shared by the login servers (SSHD.BIN, FTPD.BIN): one thread per connection,
   which becomes the user who signed in, client checks, files and START/STOP. */
#include "user_api.h"
#include "fs_metadata.h"
#include "storage_api.h"
#include "transport.h"

#define SRV_CONNECTIONS 16
#define SRV_SERVICES "/home/_system/services"
#define SRV_PATH FS_META_PATH_MAX
static const struct KernelApi* api;

/* ---- text ------------------------------------------------------------ */
static usize s_len(const char* s){usize n=0;while(s[n])n++;return n;}
static int s_eq(const char* a,const char* b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static char s_low(char c){return c>='A'&&c<='Z'?(char)(c+32):c;}
static int s_eqi(const char* a,const char* b){while(*a&&s_low(*a)==s_low(*b)){a++;b++;}return s_low(*a)==s_low(*b);}
static void s_move(void* d,const void* s,usize n){u8* a=d;const u8* b=s;if(a<b)while(n--)*a++=*b++;else while(n){n--;a[n]=b[n];}}
static void s_zero(void* p,usize n){volatile u8* b=p;while(n--)*b++=0;}
/* Appends; 0 if it did not fit (the text is then cut). */
static int s_add(char* out,usize cap,const char* s){
    usize n=s_len(out);while(*s&&n+1<cap)out[n++]=*s++;
    out[n]=0;return !*s;
}
static int s_set(char* out,usize cap,const char* s){out[0]=0;return s_add(out,cap,s);}
static void s_num(char* out,usize cap,u32 v,int digits){
    char t[12];int n=11;t[n]=0;do{t[--n]=(char)('0'+v%10);v/=10;digits--;}while((v||digits>0)&&n);s_add(out,cap,t+n);
}
static u32 s_u32(const char** p){u32 v=0;while(**p>='0'&&**p<='9')v=v*10+(u32)(*(*p)++-'0');return v;}
static const char* s_word(const char* p,char* out,usize cap){
    usize n=0;while(*p==' ')p++;
    while(*p&&*p!=' '){if(n+1<cap)out[n++]=*p;p++;}
    out[n]=0;return p;
}

/* ---- network --------------------------------------------------------- */
static int net_call(u32 op,u32 h,void* data,usize n,usize* done,u32 timeout){
    struct NetTransportRequest r={NET_TRANSPORT_VERSION,h,0,0,{0},data,n,0,timeout};
    int rc=api->net_transport(op,&r,sizeof(r));if(done)*done=r.transferred;return rc;
}
static int net_send(u32 h,const void* data,usize n){
    return net_call(NET_TCP_SEND,h,(void*)data,n,0,30000)?-1:0;
}
/* 0 data, 1 closed, 2 nothing yet, negative error. */
static int net_recv(u32 h,void* data,usize cap,usize* n,u32 timeout){*n=0;return net_call(NET_TCP_RECV,h,data,cap,n,timeout);}
static void net_close(u32 h){(void)net_call(NET_TCP_CLOSE,h,0,0,0,0);}
static int net_listen(u16* port,u32* h){
    struct NetTransportRequest r={NET_TRANSPORT_VERSION,0,0,*port,{0},0,0,0,0};
    int rc=api->net_transport(NET_TCP_LISTEN,&r,sizeof(r));
    if(!rc){*h=r.handle;*port=r.port;}
    return rc;
}
static int net_accept(u32 listener,u32* h,u8 peer[4],u32 timeout){
    struct NetTransportRequest r={NET_TRANSPORT_VERSION,listener,0,0,{0},0,0,0,timeout};
    int rc=api->net_transport(NET_TCP_ACCEPT,&r,sizeof(r));
    if(!rc){*h=r.handle;s_move(peer,r.address,4);}
    return rc;
}

/* ---- program state --------------------------------------------------- */
static volatile int srv_idle,srv_live,srv_auth_lock,srv_log_lock,srv_fail_lock;
static u32 srv_listener;
static int srv_any;                      /* also accept from other networks */
static const char* srv_name;
static void lock(volatile int* l){while(__sync_lock_test_and_set(l,1))api->yield();}
static void unlock(volatile int* l){__sync_lock_release(l);}

static void srv_log(const u8* peer,const char* what,const char* who){
    char line[160];s_set(line,sizeof(line),srv_name);s_add(line,sizeof(line),": ");
    if(peer)for(int i=0;i<4;i++){s_num(line,sizeof(line),peer[i],1);s_add(line,sizeof(line),i<3?".":" ");}
    s_add(line,sizeof(line),what);
    /* Names come from the network: never print control characters. */
    usize n=s_len(line);
    while(who&&*who&&n+2<sizeof(line)){char c=*who++;line[n++]=c>=32&&c<127?c:'?';}
    line[n++]='\n';line[n]=0;
    lock(&srv_log_lock);api->print(line);unlock(&srv_log_lock);
}
/* Only this network, unless the server was started with ANY. */
static int srv_allowed(const u8* peer){
    struct NetDebugInfo d;s_zero(&d,sizeof(d));
    if(srv_any)return 1;
    if(api->net_get_debug(&d)||!(d.subnet[0]|d.subnet[1]|d.subnet[2]|d.subnet[3]))return 0;
    for(int i=0;i<4;i++)if((peer[i]^d.ip[i])&d.subnet[i])return 0;
    return 1;
}

/* ---- signing in ------------------------------------------------------ */
#define SRV_FAILS 10                     /* per address, within the window */
#define SRV_FAIL_WINDOW 600000U
static struct {u8 ip[4];u32 count,since;} srv_fails[32];
static int srv_blocked(const u8* ip,int failed){
    int hit=-1,oldest=0;u32 now=api->uptime_ms();
    lock(&srv_fail_lock);
    for(int i=0;i<32;i++){
        if(srv_fails[i].count&&now-srv_fails[i].since>SRV_FAIL_WINDOW)srv_fails[i].count=0;
        if(srv_fails[i].count&&!((srv_fails[i].ip[0]^ip[0])|(srv_fails[i].ip[1]^ip[1])|(srv_fails[i].ip[2]^ip[2])|(srv_fails[i].ip[3]^ip[3])))hit=i;
        if(!srv_fails[i].count||(srv_fails[oldest].count&&srv_fails[i].since<srv_fails[oldest].since))oldest=i;
    }
    if(failed){
        if(hit<0){hit=oldest;s_move(srv_fails[hit].ip,ip,4);srv_fails[hit].count=0;}
        srv_fails[hit].count++;srv_fails[hit].since=now;
    }
    int blocked=hit>=0&&srv_fails[hit].count>=SRV_FAILS;
    unlock(&srv_fail_lock);return blocked;
}
/* 0: the calling thread now is that user. Checks one password at a time, so
   guessing cannot be sped up with more connections. */
static int srv_login(const u8* peer,const char* name,const char* password,struct UserInfo* user){
    struct UserRequest r;int rc;
    s_zero(&r,sizeof(r));
    if(srv_blocked(peer,0)||!*password||!s_set(r.name,sizeof(r.name),name)||!s_set(r.password,sizeof(r.password),password)){
        s_zero(&r,sizeof(r));srv_log(peer,"sign-in refused: ",name);return -1;
    }
    lock(&srv_auth_lock);
    u32 start=api->uptime_ms();
    /* The account database is busy while somebody else signs in. */
    while((rc=api->user_control(USER_AUTHENTICATE,&r,user,sizeof(*user)))==USER_BUSY&&api->uptime_ms()-start<20000U)api->yield();
    if(!rc)while((rc=api->user_control(USER_LOGIN,&r,0,0))==USER_BUSY&&api->uptime_ms()-start<20000U)api->yield();
    unlock(&srv_auth_lock);
    s_zero(&r,sizeof(r));
    if(rc){(void)srv_blocked(peer,1);srv_log(peer,"wrong name or password: ",name);return -1;}
    srv_log(peer,"signed in: ",user->name);return 0;
}

/* ---- connections ----------------------------------------------------- */
static void srv_client(u32 handle,const u8* peer);   /* the server itself */
static void srv_worker(void* unused){
    (void)unused;u32 h=0;u8 peer[4];int rc;
    do rc=net_accept(srv_listener,&h,peer,1000);while(rc==2);
    __sync_fetch_and_sub(&srv_idle,1);
    if(!rc){
        if(!srv_allowed(peer))srv_log(peer,"refused: not on this network",0);
        else if(srv_blocked(peer,0))srv_log(peer,"refused: too many wrong passwords",0);
        else srv_client(h,peer);
        net_close(h);
    }else{u32 t=api->uptime_ms();while(api->uptime_ms()-t<1000U)api->yield();}   /* network down */
    /* This thread may now be another user: it never serves a second client. */
    __sync_fetch_and_sub(&srv_live,1);
}
static void srv_run(u16 port){
    int rc=net_listen(&port,&srv_listener);
    if(rc){srv_log(0,rc==NET_TRANSPORT_PERMISSION?"needs an administrator":rc==NET_TRANSPORT_BUSY?"port already in use":"cannot listen (no network?)",0);return;}
    char text[64]="listening on port ";s_num(text,sizeof(text),port,1);
    s_add(text,sizeof(text),srv_any?" for every network":" for this network");srv_log(0,text,0);
    for(;;){
        if(!srv_idle&&srv_live<SRV_CONNECTIONS){
            __sync_fetch_and_add(&srv_idle,1);__sync_fetch_and_add(&srv_live,1);
            if(api->thread_create(srv_worker,0,0)<0){__sync_fetch_and_sub(&srv_idle,1);__sync_fetch_and_sub(&srv_live,1);}
        }
        u32 t=api->uptime_ms();do api->yield();while(api->uptime_ms()-t<20U);
    }
}

/* ---- command line ---------------------------------------------------- */
static int srv_other(void){              /* pid of the running server, or 0 */
    static struct ProcessInfo p;int self=api->proc_getpid();
    usize n=s_len(srv_name);
    for(usize i=0;api->proc_list(i,&p)>0;i++){
        usize l=s_len(p.path);
        /* Threads list the program's path too, with their own pid. */
        if(p.pid!=self&&l>n+4&&s_eqi(p.path+l-4,".BIN")&&p.path[l-n-5]=='/'&&!s_eq(p.args,"[thread]")&&s_eqi(p.args,"")==0){
            char name[32];usize k=0;for(;k<n&&k+1<sizeof(name);k++)name[k]=p.path[l-n-4+k];name[k]=0;
            const char* a=p.args;char word[16];s_word(a,word,sizeof(word));
            if(s_eqi(name,srv_name)&&s_eqi(word,"SERVE"))return p.pid;
        }
    }
    return 0;
}
static void srv_usage(const char* about,u16 port){
    char t[96];
    api->print(about);api->print("\n");
    static const char* const lines[][2]={
        {" START [port] [ANY]    ","start now, until the computer is turned off\n"},
        {" ENABLE [port] [ANY]   ","start now and at every boot\n"},
        {" STOP                  ","stop now\n"},{" DISABLE               ","stop now and do not start at boot\n"},
        {" STATUS                ","is it running?\n"}};
    for(int i=0;i<5;i++){api->print("  ");api->print(srv_name);api->print(lines[i][0]);api->print(lines[i][1]);}
    s_set(t,sizeof(t),"The normal port is ");s_num(t,sizeof(t),port,1);
    s_add(t,sizeof(t),". Without ANY only computers on this network may connect.\n");api->print(t);
}
static int srv_service(int enable,const char* args){
    char dir[96],file[128],json[320],low[16];usize i=0;
    for(;srv_name[i]&&i+1<sizeof(low);i++)low[i]=s_low(srv_name[i]);
    low[i]=0;
    s_set(dir,sizeof(dir),SRV_SERVICES "/");s_add(dir,sizeof(dir),low);
    s_set(file,sizeof(file),dir);s_add(file,sizeof(file),"/service.json");
    if(!enable){
        if(!api->fs_is_file(file))return 0;
        return api->fs_delete_file(file)?-1:(api->fs_rmdir(dir),0);
    }
    if(!api->fs_is_dir(SRV_SERVICES)&&api->fs_mkdir(SRV_SERVICES))return -1;
    if(!api->fs_is_dir(dir)&&api->fs_mkdir(dir))return -1;
    s_set(json,sizeof(json),"{\"BIN_PATH\": \"/SDOS/TERM/TOOLS/");s_add(json,sizeof(json),srv_name);
    s_add(json,sizeof(json),".BIN\", \"RUN_AS\": \"_system\", \"ARGS\": \"");s_add(json,sizeof(json),args);
    if(!s_add(json,sizeof(json),"\"}\n"))return -1;
    return api->fs_write_file(file,json,s_len(json));
}
/* Returns 1 when the caller should serve on *port. */
static int srv_command(const char* about,u16* port){
    char word[16],args[64]="SERVE";const char* p=api->get_command_line();
    if(!p)p="";
    if(!api->net_transport||!api->thread_create||!api->user_control){srv_log(0,"this kernel is too old",0);return 0;}
    p=s_word(p,word,sizeof(word));
    int serve=s_eqi(word,"SERVE"),start=s_eqi(word,"START"),enable=s_eqi(word,"ENABLE");
    int stop=s_eqi(word,"STOP"),disable=s_eqi(word,"DISABLE");
    if(serve||start||enable){
        for(;;){
            char option[16];p=s_word(p,option,sizeof(option));if(!*option)break;
            const char* q=option;u32 n=s_u32(&q);
            if(s_eqi(option,"ANY"))srv_any=1;
            else if(q!=option&&!*q&&s_len(option)<6&&n&&n<65536)*port=(u16)n;
            else{srv_usage(about,*port);return 0;}
        }
        if(serve)return 1;
    }else if(s_eqi(word,"STATUS")){
        srv_log(0,srv_other()?"running":"not running",0);return 0;
    }else if(!stop&&!disable){srv_usage(about,*port);return 0;}
    struct UserInfo me;
    if(api->user_control(USER_CURRENT,0,&me,sizeof(me))||!me.superadmin){srv_log(0,"needs an administrator",0);return 0;}
    int pid=srv_other();
    if(stop||disable){
        if(disable&&srv_service(0,0))srv_log(0,"could not remove the service",0);
        if(pid&&api->proc_kill(pid))srv_log(0,"could not stop it",0);
        else srv_log(0,pid?"stopped":"was not running",0);
        return 0;
    }
    s_add(args,sizeof(args)," ");s_num(args,sizeof(args),*port,1);if(srv_any)s_add(args,sizeof(args)," ANY");
    if(enable){
        if(srv_service(1,args)){srv_log(0,"could not save the service",0);return 0;}
        srv_log(0,"will start at every boot",0);
    }
    if(pid){srv_log(0,enable?"already running; the new settings apply after a restart of it":"already running",0);return 0;}
    /* As _system, and outside this terminal's own user session. */
    struct UserLaunchRequest r;struct UserLaunchResult out;
    s_zero(&r,sizeof(r));r.size=sizeof(r);
    s_set(r.path,sizeof(r.path),"/SDOS/TERM/TOOLS/");s_add(r.path,sizeof(r.path),srv_name);s_add(r.path,sizeof(r.path),".BIN");
    s_set(r.args,sizeof(r.args),args);
    if(api->user_control(USER_RUN_AS,(const struct UserRequest*)&r,(struct UserInfo*)&out,sizeof(out)))srv_log(0,"could not start",0);
    else srv_log(0,"starting",0);
    return 0;
}

/* ---- files ----------------------------------------------------------- */
/* 0, or a negative storage error. *link: the path itself is a symbolic link. */
static int file_stat(const char* path,struct FsMetadata* m){
    struct FsMetadataRequest r;s_zero(&r,sizeof(r));s_zero(m,sizeof(*m));
    r.size=sizeof(r);if(!s_set(r.path,sizeof(r.path),path))return -1;
    if(s_eq(path,"/")){m->is_directory=1;return 0;}
    if(!api->storage_control(STORAGE_FS_METADATA_GET,&r,sizeof(r)))*m=r.info;
    if(api->fs_is_dir(path)){m->is_directory=1;return 0;}
    if(!api->fs_is_file(path))return -1;
    m->is_directory=0;
    usize n=0;if(api->fs_get_file_size(path,&n))return -1;
    m->byte_size=(u32)n;return 0;
}
static int file_is_link(const char* path,char* target,usize cap){return api->fs_readlink&&!api->fs_readlink(path,target,cap);}
/* 0 entry, 1 end, negative error. */
static int file_list(const char* path,u32 index,struct FsDirEntry* e){
    struct FsReadDirRequest r;s_zero(&r,sizeof(r));
    r.size=sizeof(r);r.index=index;if(!s_set(r.path,sizeof(r.path),path))return -1;
    int rc=api->storage_control(STORAGE_FS_READ_DIR,&r,sizeof(r));
    if(!rc)*e=r.entry;
    return rc==STORAGE_OK?0:rc==STORAGE_END?1:-1;
}
/* Absolute, without "." and "..". base must already be absolute. */
static int path_join(char* out,usize cap,const char* base,const char* name){
    char t[SRV_PATH*2];usize n=0;const char* p;
    if(*name=='/')s_set(t,sizeof(t),"");else s_set(t,sizeof(t),base);
    if(!s_add(t,sizeof(t),"/")||!s_add(t,sizeof(t),name))return -1;
    if(cap<2)return -1;
    for(p=t;*p;){
        while(*p=='/')p++;
        const char* part=p;while(*p&&*p!='/'){if((u8)*p<32||*p=='\\'||*p==':')return -1;p++;}
        usize l=(usize)(p-part);
        if(!l||(l==1&&*part=='.'))continue;
        if(l==2&&part[0]=='.'&&part[1]=='.'){while(n&&out[--n]!='/'){}continue;}
        if(n+l+2>cap)return -1;
        out[n++]='/';s_move(out+n,part,l);n+=l;
    }
    if(!n)out[n++]='/';
    out[n]=0;return 0;
}
/* Files can only grow at the end, so uploads collect here in large pieces. */
#define UPLOAD_BUFFER (512U*1024U)
struct Upload {char path[SRV_PATH];u8* data;usize used;u32 size;int failed;};
static int upload_flush(struct Upload* u){
    if(u->used&&!u->failed){if(api->fs_append_file(u->path,u->data,u->used))u->failed=1;else u->size+=(u32)u->used;}
    u->used=0;return u->failed?-1:0;
}
static int upload_open(struct Upload* u,const char* path,int truncate){
    s_zero(u,sizeof(*u));struct FsMetadata m;int exists=!file_stat(path,&m);
    if(!s_set(u->path,sizeof(u->path),path)||(exists&&m.is_directory))return -1;
    if(!exists||truncate){if(api->fs_write_file(path,"",0))return -1;}
    else u->size=m.byte_size;
    u->data=api->mem_alloc(UPLOAD_BUFFER);return u->data?0:-1;
}
/* Data must follow what is there; an overlap with the buffered part is fine. */
static int upload_write(struct Upload* u,u32 offset,const u8* p,usize n){
    if(u->failed)return -1;
    if(offset<u->size||offset-u->size>u->used||n>0xffffffffU-offset)return -2;
    while(n){
        usize at=offset-u->size,take=UPLOAD_BUFFER-at;if(take>n)take=n;
        s_move(u->data+at,p,take);if(at+take>u->used)u->used=at+take;
        p+=take;n-=take;offset+=(u32)take;
        if(u->used==UPLOAD_BUFFER&&upload_flush(u))return -1;
    }
    return 0;
}
static int upload_close(struct Upload* u){
    if(!u->data)return 0;
    int rc=upload_flush(u);api->mem_free(u->data);u->data=0;return rc;
}
/* The clock is treated as UTC: SDOS keeps no time zone. */
static u32 days_of(u32 y,u32 m,u32 d){if(m<3){y--;m+=12;}return 365*y+y/4-y/100+y/400+(153*(m-3)+2)/5+d-719469U;}
static u32 time_unix(const struct FsTimestamp* t){
    if(t->year<1970||!t->month||!t->day)return 0;
    return days_of(t->year,t->month,t->day)*86400U+t->hour*3600U+t->minute*60U+t->second;
}
static void time_from_unix(u32 v,struct FsTimestamp* t){
    u32 days=v/86400U,rest=v%86400U,y=1970,m=1;s_zero(t,sizeof(*t));
    while(days>=days_of(y+1,1,1)-days_of(y,1,1)){days-=days_of(y+1,1,1)-days_of(y,1,1);y++;}
    while(m<12&&days>=days_of(y,m+1,1)-days_of(y,m,1)){days-=days_of(y,m+1,1)-days_of(y,m,1);m++;}
    t->year=(u16)y;t->month=(u8)m;t->day=(u8)(days+1);
    t->hour=(u8)(rest/3600);t->minute=(u8)(rest/60%60);t->second=(u8)(rest%60);
}
static u32 time_now(void){
    struct RtcDateTime r;if(api->rtc_get_time(&r))return 0;
    struct FsTimestamp t={(u16)(2000+r.year),r.month,r.day,r.hour,r.minute,r.second,0};return time_unix(&t);
}
static int file_set_time(const char* path,u32 when){
    struct FsMetadataRequest r;s_zero(&r,sizeof(r));r.size=sizeof(r);r.fields=FS_META_MODIFIED;
    if(!s_set(r.path,sizeof(r.path),path))return -1;
    time_from_unix(when,&r.info.modified);return api->storage_control(STORAGE_FS_METADATA_SET,&r,sizeof(r));
}
/* "drwxr-xr-x 1 owner sdos      1234 Dec 22 21:40 name" */
static void file_long_name(char* out,usize cap,const char* name,const struct FsMetadata* m,int link,const char* owner){
    static const char months[]="JanFebMarAprMayJunJulAugSepOctNovDec";
    const struct FsTimestamp* t=&m->modified;char size[12]="",month[4]="Jan";
    s_set(out,cap,link?"lrwxrwxrwx 1 ":m->is_directory?"drwxr-xr-x 1 ":m->attributes&1?"-r--r--r-- 1 ":"-rw-r--r-- 1 ");
    s_add(out,cap,owner);s_add(out,cap," sdos ");
    s_num(size,sizeof(size),m->is_directory?0:m->byte_size,1);
    for(usize n=s_len(size);n<10;n++)s_add(out,cap," ");
    s_add(out,cap,size);s_add(out,cap," ");
    if(t->month>=1&&t->month<=12)s_move(month,months+(t->month-1)*3,3);
    s_add(out,cap,month);s_add(out,cap," ");s_num(out,cap,t->day?t->day:1,2);s_add(out,cap," ");
    struct RtcDateTime now;
    if(!api->rtc_get_time(&now)&&t->year==2000+now.year){s_num(out,cap,t->hour,2);s_add(out,cap,":");s_num(out,cap,t->minute,2);}
    else{s_add(out,cap," ");s_num(out,cap,t->year?t->year:1980,4);}
    s_add(out,cap," ");s_add(out,cap,name);
}
#endif
