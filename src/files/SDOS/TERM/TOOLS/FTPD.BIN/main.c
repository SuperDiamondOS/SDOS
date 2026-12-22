/* FTPD: FTP server (RFC 959, 2428, 3659). Passive transfers only.
   FTP sends passwords and files unencrypted; SSHD's SFTP does not. */
#include "server_common.h"

#define LINE_MAX 1200
#define IDLE_MS 600000U
#define DATA_CHUNK 262144U
struct Ftp {
    u32 h;const u8* peer;
    int in;                              /* signed in */
    char name[64],cwd[SRV_PATH],from[SRV_PATH];
    struct UserInfo user;
    u32 listener,rest;                   /* waiting data connection, REST offset */
    char line[LINE_MAX],buffer[LINE_MAX];
    usize used;
    u8* data;
};

static int reply(struct Ftp* f,const char* text){
    char out[LINE_MAX+64];
    if(!s_set(out,sizeof(out)-2,text))return -1;
    s_add(out,sizeof(out),"\r\n");return net_send(f->h,out,s_len(out));
}
/* One line without CR LF, telnet option bytes removed. 0 ok, -1 end. */
static int read_line(struct Ftp* f){
    u32 start=api->uptime_ms();
    for(;;){
        for(usize i=0;i<f->used;i++)if(f->buffer[i]=='\n'){
            usize n=0;
            for(usize k=0;k<i;k++)if((u8)f->buffer[k]<240&&f->buffer[k]!='\r')f->line[n++]=f->buffer[k];
            f->line[n]=0;s_move(f->buffer,f->buffer+i+1,f->used-i-1);f->used-=i+1;
            for(usize k=0;k<n;k++)if((u8)f->line[k]<32)f->line[k]='?';
            return 0;
        }
        if(f->used==sizeof(f->buffer))return -1;
        usize got;int rc=net_recv(f->h,f->buffer+f->used,sizeof(f->buffer)-f->used,&got,1000);
        if(rc&&rc!=2)return -1;
        f->used+=got;
        if(api->uptime_ms()-start>(f->in?IDLE_MS:60000U)){(void)reply(f,"421 Idle for too long.");return -1;}
    }
}

/* ---- data connections ------------------------------------------------- */
static void data_forget(struct Ftp* f){if(f->listener)net_close(f->listener);f->listener=0;}
static void passive(struct Ftp* f,int extended){
    struct NetDebugInfo d;u16 port=0;char t[96];s_zero(&d,sizeof(d));data_forget(f);
    /* 50000-50099: a range small enough to open in a firewall. */
    static volatile u32 next;
    int rc=-1;
    for(int i=0;i<100&&rc;i++){port=(u16)(50000U+__sync_fetch_and_add(&next,1)%100U);rc=net_listen(&port,&f->listener);}
    if(rc||api->net_get_debug(&d)){f->listener=rc?0:f->listener;data_forget(f);(void)reply(f,"425 Cannot open a data port.");return;}
    if(extended){s_set(t,sizeof(t),"229 Entering extended passive mode (|||");s_num(t,sizeof(t),port,1);s_add(t,sizeof(t),"|)");}
    else{
        s_set(t,sizeof(t),"227 Entering passive mode (");
        for(int i=0;i<4;i++){s_num(t,sizeof(t),d.ip[i],1);s_add(t,sizeof(t),",");}
        s_num(t,sizeof(t),port>>8,1);s_add(t,sizeof(t),",");s_num(t,sizeof(t),port&255,1);s_add(t,sizeof(t),").");
    }
    (void)reply(f,t);
}
/* Announces the transfer and waits for the client on the passive port. */
static int data_open(struct Ftp* f,u32* h){
    if(!f->listener){(void)reply(f,"425 Use PASV or EPSV first.");return -1;}
    if(!f->data&&!(f->data=api->mem_alloc(DATA_CHUNK))){data_forget(f);(void)reply(f,"451 Out of memory.");return -1;}
    if(reply(f,"150 Opening the data connection."))return -1;
    u8 peer[4];u32 start=api->uptime_ms();
    while(api->uptime_ms()-start<30000U){
        int rc=net_accept(f->listener,h,peer,1000);
        if(rc==2)continue;
        if(rc)break;
        /* Somebody else must not be able to take over the transfer. */
        int same=1;for(int i=0;i<4;i++)same&=peer[i]==f->peer[i];
        if(same){data_forget(f);return 0;}
        net_close(*h);
    }
    data_forget(f);(void)reply(f,"425 No data connection.");return -1;
}
static void send_file(struct Ftp* f,const char* path){
    struct FsMetadata m;u32 h,at=f->rest;f->rest=0;u8 b;usize got=0;
    if(file_stat(path,&m)||m.is_directory){(void)reply(f,"550 No such file.");return;}
    if(m.byte_size&&api->fs_read_area(path,0,&b,1,&got)){(void)reply(f,"550 Permission denied.");return;}
    if(data_open(f,&h))return;
    int rc=0;
    while(at<m.byte_size&&!rc){
        usize n=m.byte_size-at;if(n>DATA_CHUNK)n=DATA_CHUNK;
        if(api->fs_read_area(path,at,f->data,n,&got)||!got)rc=1;
        else if(net_send(h,f->data,got))rc=2;
        else at+=(u32)got;
    }
    net_close(h);
    (void)reply(f,!rc?"226 Transfer complete.":rc==1?"451 Read error.":"426 Connection lost.");
}
static void receive_file(struct Ftp* f,const char* path,int append){
    struct Upload up;u32 h,at=f->rest,start=0;f->rest=0;
    if(!f->listener){(void)reply(f,"425 Use PASV or EPSV first.");return;}
    if(upload_open(&up,path,!append&&!at)){(void)upload_close(&up);data_forget(f);(void)reply(f,"553 Cannot write there.");return;}
    if(append)at=up.size;
    /* A resumed upload continues exactly where the file ends. */
    if(at!=up.size){(void)upload_close(&up);data_forget(f);(void)reply(f,"554 Can only continue at the end of the file.");return;}
    if(data_open(f,&h)){(void)upload_close(&up);return;}
    int rc;usize got;start=api->uptime_ms();
    for(;;){
        rc=net_recv(h,f->data,DATA_CHUNK,&got,1000);
        if(rc==2){if(api->uptime_ms()-start>120000U)break;continue;}
        if(rc)break;
        start=api->uptime_ms();
        if(got>0xffffffffU-at||upload_write(&up,at,f->data,got)){rc=-100;break;}
        at+=(u32)got;
    }
    net_close(h);
    int bad=upload_close(&up);
    (void)reply(f,rc==-100||bad?"452 Write error (disk full?).":rc==1?"226 Transfer complete.":"426 Connection lost; the file is incomplete.");
}
static void stamp(char* out,usize cap,const struct FsTimestamp* t){
    s_num(out,cap,t->year?t->year:1980,4);s_num(out,cap,t->month?t->month:1,2);s_num(out,cap,t->day?t->day:1,2);
    s_num(out,cap,t->hour,2);s_num(out,cap,t->minute,2);s_num(out,cap,t->second,2);
}
static void facts(char* out,usize cap,const struct FsMetadata* m){
    s_add(out,cap,m->is_directory?"type=dir;":"type=file;size=");
    if(!m->is_directory){s_num(out,cap,m->byte_size,1);s_add(out,cap,";");}
    s_add(out,cap,"modify=");stamp(out,cap,&m->modified);s_add(out,cap,"; ");
}
static int list_line(struct Ftp* f,char kind,const char* name,const struct FsMetadata* m,int link,usize* n,u32 h){
    char line[FS_NAME_MAX+128];line[0]=0;
    if(kind=='N')s_set(line,sizeof(line),name);
    else if(kind=='M'){facts(line,sizeof(line),m);s_add(line,sizeof(line),name);}
    else file_long_name(line,sizeof(line),name,m,link,f->user.name);
    for(char* p=line;*p;p++)if((u8)*p<32)*p='?';
    usize l=s_len(line);
    if(*n+l+2>DATA_CHUNK){if(net_send(h,f->data,*n))return -1;*n=0;}
    s_move(f->data+*n,line,l);*n+=l;f->data[(*n)++]='\r';f->data[(*n)++]='\n';return 0;
}
static void send_list(struct Ftp* f,const char* path,char kind){
    struct FsMetadata m;struct FsDirEntry e;u32 h;usize n=0;int rc=0;
    if(file_stat(path,&m)||(kind=='M'&&!m.is_directory)){(void)reply(f,"550 No such folder.");return;}
    if(m.is_directory&&file_list(path,0,&e)<0){(void)reply(f,"550 Permission denied.");return;}
    if(data_open(f,&h))return;
    if(!m.is_directory){
        const char* name=path;for(const char* p=path;*p;p++)if(*p=='/')name=p+1;
        rc=list_line(f,kind,name,&m,0,&n,h);
    }else for(u32 i=0;!rc;i++){
        char full[SRV_PATH],target[SRV_PATH];int link=0;
        int end=file_list(path,i,&e);if(end){if(end<0)rc=1;break;}
        if(s_eq(e.name,".")||s_eq(e.name,".."))continue;
        s_zero(&m,sizeof(m));
        if(!path_join(full,sizeof(full),path,e.name)){link=file_is_link(full,target,sizeof(target));(void)file_stat(full,&m);}
        m.is_directory=e.is_directory;if(!m.byte_size)m.byte_size=e.size;
        rc=list_line(f,kind,e.name,&m,link,&n,h);
    }
    if(!rc&&n)rc=net_send(h,f->data,n);
    net_close(h);(void)reply(f,rc?"426 The list is incomplete.":"226 Done.");
}

/* ---- commands --------------------------------------------------------- */
static void done(struct Ftp* f,int rc){(void)reply(f,rc?"550 Failed.":"250 Done.");}
static void number_reply(struct Ftp* f,u32 v){char t[32]="213 ";s_num(t,sizeof(t),v,1);(void)reply(f,t);}
static void quoted_path(struct Ftp* f,const char* code,const char* path){
    char t[SRV_PATH*2+16];s_set(t,sizeof(t),code);usize n=s_len(t);t[n++]='"';
    for(;*path&&n+4<sizeof(t);path++){if(*path=='"')t[n++]='"';t[n++]=*path;}
    t[n++]='"';t[n]=0;(void)reply(f,t);
}
/* 0: continue, 1: the client leaves. */
static int command(struct Ftp* f){
    char verb[8],path[SRV_PATH];struct FsMetadata m;usize n=0;const char* arg=f->line;
    while(*arg&&*arg!=' '){if(n+1<sizeof(verb))verb[n++]=*arg;arg++;}
    verb[n]=0;if(*arg==' ')arg++;
#define IS(name) s_eqi(verb,name)
    if(IS("QUIT")){(void)reply(f,"221 Goodbye.");return 1;}
    if(IS("NOOP")){(void)reply(f,"200 OK.");return 0;}
    if(IS("SYST")){(void)reply(f,"215 UNIX Type: L8");return 0;}
    if(IS("FEAT")){(void)reply(f,"211-Features:\r\n EPSV\r\n MDTM\r\n MFMT\r\n MLST type*;size*;modify*;\r\n PASV\r\n REST STREAM\r\n SIZE\r\n UTF8\r\n211 End");return 0;}
    if(IS("OPTS")){(void)reply(f,s_eqi(arg,"UTF8 ON")||s_eqi(arg,"UTF8")?"200 OK.":"501 Unknown option.");return 0;}
    if(IS("AUTH")){(void)reply(f,"502 No encryption here; use SFTP (SSHD).");return 0;}
    if(IS("USER")){
        if(f->in){(void)reply(f,"530 Already signed in.");return 0;}
        s_set(f->name,sizeof(f->name),arg);(void)reply(f,"331 Password?");return 0;
    }
    if(IS("PASS")){
        if(f->in||!*f->name){(void)reply(f,"503 USER first.");return 0;}
        int bad=srv_login(f->peer,f->name,arg,&f->user);
        s_zero(f->line,sizeof(f->line));
        if(bad){
            f->name[0]=0;(void)reply(f,"530 Wrong name or password.");
            return ++f->rest>=5;            /* REST is unused before sign-in */
        }
        f->in=1;f->rest=0;s_set(f->cwd,sizeof(f->cwd),f->user.home);
        if(!api->fs_is_dir(f->cwd))s_set(f->cwd,sizeof(f->cwd),"/");
        (void)reply(f,"230 Signed in.");return 0;
    }
    if(!f->in){(void)reply(f,"530 Sign in first.");return 0;}
    if(IS("TYPE")){(void)reply(f,s_low(*arg)=='i'||s_low(*arg)=='a'?"200 OK, always binary.":"504 Unknown type.");return 0;}
    if(IS("MODE")){(void)reply(f,s_eqi(arg,"S")?"200 OK.":"504 Only stream mode.");return 0;}
    if(IS("STRU")){(void)reply(f,s_eqi(arg,"F")?"200 OK.":"504 Only files.");return 0;}
    if(IS("ALLO")){(void)reply(f,"202 Not needed.");return 0;}
    if(IS("ABOR")){data_forget(f);(void)reply(f,"226 Nothing to stop.");return 0;}
    if(IS("PORT")||IS("EPRT")){(void)reply(f,"502 Use passive mode.");return 0;}
    if(IS("PASV")){passive(f,0);return 0;}
    if(IS("EPSV")){if(s_eqi(arg,"ALL"))(void)reply(f,"200 OK.");else passive(f,1);return 0;}
    if(IS("PWD")||IS("XPWD")){quoted_path(f,"257 ",f->cwd);return 0;}
    if(IS("REST")){
        const char* p=arg;u32 v=s_u32(&p);
        if(p==arg||*p||p-arg>10||(p-arg==10&&(arg[0]>'4'||(arg[0]=='4'&&v<4000000000U)))){(void)reply(f,"501 Bad position.");return 0;}
        f->rest=v;(void)reply(f,"350 Ready to continue there.");return 0;
    }
    if(IS("CDUP")||IS("XCUP"))arg="..";
    /* "LIST -la" is common; options have no meaning here. */
    if((IS("LIST")||IS("NLST"))&&*arg=='-'){while(*arg&&*arg!=' ')arg++;while(*arg==' ')arg++;}
    if(IS("MFMT")){
        struct FsTimestamp t;u32 v[6]={0};
        for(int i=0;i<14;i++){if(arg[i]<'0'||arg[i]>'9'){(void)reply(f,"501 Bad time.");return 0;}int k=i<4?0:(i-2)/2;v[k]=v[k]*10+(u32)(arg[i]-'0');}
        arg+=14;while(*arg&&*arg!=' ')arg++;
        if(*arg==' ')arg++;
        s_zero(&t,sizeof(t));t.year=(u16)v[0];t.month=(u8)v[1];t.day=(u8)v[2];t.hour=(u8)v[3];t.minute=(u8)v[4];t.second=(u8)v[5];
        if(t.year<1980||t.month<1||t.month>12||t.day<1||t.day>31||t.hour>23||t.minute>59||t.second>59){(void)reply(f,"501 Bad time.");return 0;}
        if(path_join(path,sizeof(path),f->cwd,arg)||file_set_time(path,time_unix(&t)))(void)reply(f,"550 Cannot set the time.");
        else{char line[64]="213 Modify=";stamp(line,sizeof(line),&t);s_add(line,sizeof(line),"; done");(void)reply(f,line);}
        return 0;
    }
    int optional=IS("LIST")||IS("NLST")||IS("MLSD")||IS("MLST")||IS("STAT")||IS("CWD")||IS("XCWD");
    if((!*arg&&!optional)||path_join(path,sizeof(path),f->cwd,arg)){(void)reply(f,"501 Bad file name.");return 0;}
    if(IS("CWD")||IS("XCWD")||IS("CDUP")||IS("XCUP")){
        struct FsDirEntry e;
        if(!api->fs_is_dir(path)||file_list(path,0,&e)<0)(void)reply(f,"550 No such folder.");
        else{s_set(f->cwd,sizeof(f->cwd),path);(void)reply(f,"250 OK.");}
        return 0;
    }
    if(IS("LIST"))send_list(f,path,'L');
    else if(IS("NLST"))send_list(f,path,'N');
    else if(IS("MLSD"))send_list(f,path,'M');
    else if(IS("MLST")){
        char t[SRV_PATH+128]="250-Info:\r\n ";
        if(file_stat(path,&m)){(void)reply(f,"550 No such file.");return 0;}
        facts(t,sizeof(t),&m);s_add(t,sizeof(t),path);s_add(t,sizeof(t),"\r\n250 End");(void)reply(f,t);
    }
    else if(IS("RETR"))send_file(f,path);
    else if(IS("STOR"))receive_file(f,path,0);
    else if(IS("APPE")){f->rest=0;receive_file(f,path,1);}
    else if(IS("SIZE")){if(file_stat(path,&m)||m.is_directory)(void)reply(f,"550 No such file.");else number_reply(f,m.byte_size);}
    else if(IS("MDTM")){
        char t[32]="213 ";if(file_stat(path,&m)){(void)reply(f,"550 No such file.");return 0;}
        stamp(t,sizeof(t),&m.modified);(void)reply(f,t);
    }
    else if(IS("DELE"))done(f,file_stat(path,&m)||m.is_directory||api->fs_delete_file(path));
    else if(IS("MKD")||IS("XMKD")){if(!file_stat(path,&m)||api->fs_mkdir(path))(void)reply(f,"550 Failed.");else quoted_path(f,"257 ",path);}
    else if(IS("RMD")||IS("XRMD"))done(f,file_stat(path,&m)||!m.is_directory||api->fs_rmdir(path));
    else if(IS("RNFR")){
        if(file_stat(path,&m)){(void)reply(f,"550 No such file.");return 0;}
        s_set(f->from,sizeof(f->from),path);(void)reply(f,"350 New name?");
    }
    else if(IS("RNTO")){
        if(!*f->from){(void)reply(f,"503 RNFR first.");return 0;}
        done(f,!file_stat(path,&m)||api->fs_rename(f->from,path));f->from[0]=0;
    }
    else (void)reply(f,"502 Unknown command.");
#undef IS
    return 0;
}
static void srv_client(u32 handle,const u8* peer){
    struct Ftp* f=api->mem_alloc(sizeof(*f));if(!f)return;
    s_zero(f,sizeof(*f));f->h=handle;f->peer=peer;
    if(!reply(f,"220 SDOS FTP server. Not encrypted: prefer SFTP."))while(!read_line(f)&&!command(f)){}
    data_forget(f);if(f->data)api->mem_free(f->data);
    if(f->in)srv_log(peer,"disconnected: ",f->user.name);
    s_zero(f,sizeof(*f));api->mem_free(f);
}
void app_main(const struct KernelApi* a){
    api=a;srv_name="FTPD";u16 port=21;
    if(srv_command("FTPD - FTP server. Passwords and files travel UNENCRYPTED; SSHD offers SFTP instead",&port))srv_run(port);
}
