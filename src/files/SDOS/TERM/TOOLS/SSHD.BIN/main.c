/* SSHD: SSH server with a shell, single commands and SFTP file transfer.
   Sign-in is with an SDOS account and its password. */
#include "ssh_transport.h"
#include "sftp.h"
#include "pty_api.h"

#define HOST_KEY_DIR "/home/_system/ssh"
#define HOST_KEY_FILE HOST_KEY_DIR "/host_ecdsa"
#define SHELL "/SDOS/TERM/CORE/TERMINAL.BIN"
#define CHANNELS 8
#define WINDOW 262144U
#define DATA_MAX 32768U
enum {KIND_NONE,KIND_PTY,KIND_SFTP};
struct Channel {
    int used,kind,terminal,shell;
    int eof_in,sent_close,got_close;
    u32 remote,window,max;               /* what the client may still receive */
    u32 credit;                          /* what it may still send */
    u32 pty,columns,rows;
    struct Sftp* sftp;
    u8* in;usize in_n;
};

/* ---- entropy: hardware only, never a guessable substitute ------------- */
static int hardware_random(u8* out,usize n){
#ifdef SDOS_ARM32
    (void)out;(void)n;return -1;
#else
    u32 a,b,c,d;__asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1),"c"(0));
    if(!(c&(1U<<30)))return -1;
    while(n){
        u32 v=0;u8 ok=0;
        for(int i=0;i<100&&!ok;i++)__asm__ volatile("rdrand %0; setc %1":"=r"(v),"=qm"(ok)::"cc");
        if(!ok)return -1;
        for(int i=0;i<4&&n;i++,n--){*out++=(u8)v;v>>=8;}
    }
    return 0;
#endif
}
static int seed(br_hmac_drbg_context* rng){
    u8 s[48];if(hardware_random(s,sizeof(s)))return -1;
    br_hmac_drbg_init(rng,&br_sha256_vtable,s,sizeof(s));s_zero(s,sizeof(s));return 0;
}
static int host_key(void){
    usize n=0;br_ec_private_key sk={BR_EC_secp256r1,host_secret,32};br_ec_public_key pk;
    if(api->fs_is_file(HOST_KEY_FILE)){
        if(api->fs_read_file(HOST_KEY_FILE,host_secret,32,&n)||n!=32)return -1;
    }else{
        br_hmac_drbg_context rng;if(seed(&rng))return -2;
        if(br_ec_keygen(&rng.vtable,&br_ec_p256_m31,&sk,host_secret,BR_EC_secp256r1)!=32)return -1;
        sk.x=host_secret;sk.xlen=32;
        if(!api->fs_is_dir(HOST_KEY_DIR)&&api->fs_mkdir(HOST_KEY_DIR))return -3;
        if(api->fs_write_file(HOST_KEY_FILE,host_secret,32))return -3;
    }
    return br_ec_compute_pub(&br_ec_p256_m31,&pk,host_public,&sk)==65?0:-1;
}
/* What clients show at the first connection. */
static void fingerprint(void){
    static const char digits[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    u8 blob[104],h[33];char t[80]="key fingerprint SHA256:";usize n=s_len(t);
    br_sha256_context s;br_sha256_init(&s);br_sha256_update(&s,blob,host_blob(blob));br_sha256_out(&s,h);h[32]=0;
    for(int bit=0;bit<256;bit+=6){int v=((h[bit/8]<<8|h[bit/8+1])>>(10-bit%8))&63;t[n++]=digits[v];}
    t[n]=0;srv_log(0,t,0);
}

/* ---- sign-in (RFC 4252) ----------------------------------------------- */
static int authenticate(struct Conn* c,struct UserInfo* user){
    char name[64],service[32],method[32],password[160];int tries=0,ready=0;
    for(;;){
        int type=next_packet(c,1000);
        if(type<0)return -1;
        if(api->uptime_ms()-c->started>120000U){disconnect(c,2,"sign-in took too long");return -1;}
        if(!type)continue;
        if(type==SSH_KEXINIT){if(key_exchange(c,0,0))return -1;continue;}
        if(type==SSH_SERVICE_REQUEST){
            if(get_text(c,service,sizeof(service))||!s_eq(service,"ssh-userauth")){disconnect(c,7,"service not available");return -1;}
            ready=1;begin(c,SSH_SERVICE_ACCEPT);put_text(c,service);send_packet(c);continue;
        }
        if(type!=50||!ready){disconnect(c,2,"sign in first");return -1;}
        int bad=get_text(c,name,sizeof(name));bad|=get_text(c,service,sizeof(service));bad|=get_text(c,method,sizeof(method));
        if(c->bad||!s_eq(service,"ssh-connection")){disconnect(c,2,"bad sign-in request");return -1;}
        if(!bad&&s_eq(method,"password")){
            int change=get_u8(c);int ok=!get_text(c,password,sizeof(password))&&!change&&!srv_login(c->peer,name,password,user);
            s_zero(password,sizeof(password));s_zero(c->p,c->n);
            if(ok){begin(c,52);send_packet(c);return c->dead?-1:0;}
            if(++tries>=5){disconnect(c,14,"too many wrong passwords");return -1;}
        }
        begin(c,51);put_text(c,"password");put_u8(c,0);send_packet(c);
    }
}

/* ---- channels (RFC 4254) ---------------------------------------------- */
static void channel_head(struct Conn* c,struct Channel* ch,u8 type){begin(c,type);put_u32(c,ch->remote);}
static void channel_data(struct Conn* c,struct Channel* ch,const void* p,usize n){
    channel_head(c,ch,94);put_blob(c,p,n);send_packet(c);ch->window-=(u32)n;
}
static usize room(struct Channel* ch){usize n=ch->window<ch->max?ch->window:ch->max;return n<DATA_MAX?n:DATA_MAX;}
static void channel_stop(struct Channel* ch){
    if(ch->kind==KIND_PTY){struct PtyRequest r={.size=sizeof(r),.id=ch->pty};(void)api->pty_control(PTY_CLOSE,&r,sizeof(r));}
    if(ch->sftp){sftp_end(ch->sftp);api->mem_free(ch->sftp);ch->sftp=0;}
    ch->kind=KIND_NONE;
}
static void channel_close(struct Conn* c,struct Channel* ch,int with_status){
    if(ch->sent_close)return;
    channel_stop(ch);
    if(with_status){channel_head(c,ch,98);put_text(c,"exit-status");put_u8(c,0);put_u32(c,0);send_packet(c);}
    channel_head(c,ch,96);send_packet(c);channel_head(c,ch,97);send_packet(c);ch->sent_close=1;
}
/* The first n waiting bytes were used; let the client send as much again. */
static void consumed(struct Conn* c,struct Channel* ch,usize n){
    s_move(ch->in,ch->in+n,ch->in_n-n);ch->in_n-=n;
    u32 free=WINDOW-(u32)ch->in_n-ch->credit;
    if(free>=WINDOW/4&&!ch->eof_in&&!ch->sent_close){channel_head(c,ch,93);put_u32(c,free);send_packet(c);ch->credit+=free;}
}
static int start_program(struct Channel* ch,const char* args){
    struct PtyRequest r={.size=sizeof(r),.flags=ch->terminal?PTY_TERMINAL:0,.columns=ch->columns,.rows=ch->rows};
    if(ch->kind!=KIND_NONE||!api->pty_control||api->pty_control(PTY_OPEN,&r,sizeof(r)))return -1;
    r.path=SHELL;r.args=args;
    if(api->pty_control(PTY_SPAWN,&r,sizeof(r))){(void)api->pty_control(PTY_CLOSE,&r,sizeof(r));return -1;}
    ch->pty=r.id;ch->kind=KIND_PTY;return 0;
}
static int pty_send(struct Channel* ch,const void* p,usize n,usize* done){
    struct PtyRequest r={.size=sizeof(r),.id=ch->pty,.data=(void*)p,.length=n};
    int rc=api->pty_control(PTY_WRITE,&r,sizeof(r));*done=r.transferred;return rc;
}
/* Moves what can be moved without waiting. 1 if anything happened. */
static int channel_pump(struct Conn* c,struct Channel* ch){
    int busy=0;
    if(ch->sent_close||c->dead)return 0;
    if(ch->kind==KIND_PTY){
        usize n=0;
        if(ch->in_n&&!pty_send(ch,ch->in,ch->in_n,&n)&&n){consumed(c,ch,n);busy=1;}
        /* "command | ssh host": end the shell after the last line. */
        if(ch->eof_in==1&&!ch->in_n&&ch->shell&&!pty_send(ch,"\nEXIT\n",6,&n)&&n)ch->eof_in=2;
        u8 data[4096];usize space=room(ch);
        struct PtyRequest r={.size=sizeof(r),.id=ch->pty,.data=data,.length=space<sizeof(data)?space:sizeof(data)};
        if(!r.length)return busy;
        int rc=api->pty_control(PTY_READ,&r,sizeof(r));
        if(!rc){channel_data(c,ch,data,r.transferred);return 1;}
        if(rc!=PTY_PENDING){channel_close(c,ch,1);return 1;}
    }else if(ch->kind==KIND_SFTP){
        struct Sftp* s=ch->sftp;usize used=0;
        while(ch->in_n-used>=4&&s->out_n<SFTP_OUT-40000U){
            u32 n=be32(ch->in+used);
            if(!n||n>SFTP_PACKET){channel_close(c,ch,0);return 1;}
            if(ch->in_n-used-4<n)break;
            sftp_request(s,ch->in+used+4,n);used+=4+n;
        }
        if(used){consumed(c,ch,used);busy=1;}
        usize at=0,n;
        while(at<s->out_n&&(n=room(ch))&&!c->dead){if(n>s->out_n-at)n=s->out_n-at;channel_data(c,ch,s->out+at,n);at+=n;busy=1;}
        if(at){s_move(s->out,s->out+at,s->out_n-at);s->out_n-=at;}
        if(ch->eof_in&&!s->out_n&&!used)channel_close(c,ch,1);
    }
    return busy;
}
static void channel_request(struct Conn* c,struct Channel* ch){
    char what[40],text[1000];int ok=0;
    if(get_text(c,what,sizeof(what)))what[0]=0;
    int reply=get_u8(c);
    if(s_eq(what,"pty-req")){
        u32 skip;(void)get_blob(c,&skip);ch->columns=get_u32(c);ch->rows=get_u32(c);
        if(ch->kind==KIND_NONE&&!c->bad)ok=ch->terminal=1;
    }else if(s_eq(what,"shell")){
        ch->shell=1;ok=!start_program(ch,"");
    }else if(s_eq(what,"exec")){
        s_set(text,sizeof(text),"-c ");
        ok=!get_text(c,text+3,sizeof(text)-3)&&!start_program(ch,text);
    }else if(s_eq(what,"subsystem")){
        if(!get_text(c,text,sizeof(text))&&s_eq(text,"sftp")&&ch->kind==KIND_NONE&&(ch->sftp=api->mem_alloc(sizeof(*ch->sftp)))){
            s_zero(ch->sftp,sizeof(*ch->sftp));ch->kind=KIND_SFTP;ok=1;
        }
    }else if(s_eq(what,"window-change")){
        struct PtyRequest r={.size=sizeof(r),.id=ch->pty};r.columns=get_u32(c);r.rows=get_u32(c);
        if(ch->kind==KIND_PTY)(void)api->pty_control(PTY_RESIZE,&r,sizeof(r));
        ok=1;
    }else if(s_eq(what,"signal")){
        usize n;if(ch->kind==KIND_PTY&&ch->terminal&&!get_text(c,text,sizeof(text))&&s_eq(text,"INT"))(void)pty_send(ch,"\003",1,&n);
        ok=1;
    }
    if(reply){channel_head(c,ch,ok?99:100);send_packet(c);}
}
static struct Channel* channel_find(struct Conn* c,struct Channel* list){
    u32 id=get_u32(c);
    if(c->bad||id>=CHANNELS||!list[id].used){disconnect(c,2,"unknown channel");return 0;}
    return &list[id];
}
static void channel_open(struct Conn* c,struct Channel* list){
    char type[40];int named=!get_text(c,type,sizeof(type));u32 remote=get_u32(c),window=get_u32(c),max=get_u32(c);
    if(c->bad){disconnect(c,2,"bad channel request");return;}
    int slot=0;while(slot<CHANNELS&&list[slot].used)slot++;
    int session=named&&s_eq(type,"session");u8* in=session&&slot<CHANNELS?api->mem_alloc(WINDOW):0;
    if(!in){
        begin(c,92);put_u32(c,remote);put_u32(c,session?4:1);put_text(c,session?"too many sessions":"forwarding is not supported");put_text(c,"");
        send_packet(c);return;
    }
    struct Channel* ch=&list[slot];s_zero(ch,sizeof(*ch));
    ch->used=1;ch->remote=remote;ch->window=window;ch->max=max;ch->credit=WINDOW;ch->in=in;
    begin(c,91);put_u32(c,remote);put_u32(c,(u32)slot);put_u32(c,WINDOW);put_u32(c,DATA_MAX);send_packet(c);
}
static void message(struct Conn* c,struct Channel* list,int type,struct UserInfo* user){
    struct Channel* ch;
    if(type==SSH_KEXINIT){(void)key_exchange(c,0,0);return;}
    if(type==80){                              /* global request, e.g. keepalive */
        u32 n;(void)get_blob(c,&n);if(get_u8(c)){begin(c,82);send_packet(c);}
        return;
    }
    if(type==90){channel_open(c,list);return;}
    if(type<91||type>100){u32 seq=c->rx.seq-1;begin(c,SSH_UNIMPLEMENTED);put_u32(c,seq);send_packet(c);return;}
    if(!(ch=channel_find(c,list)))return;
    if(type==93){
        u32 n=get_u32(c);if(n>0xffffffffU-ch->window){disconnect(c,2,"window too large");return;}
        ch->window+=n;
    }else if(type==94){
        u32 n;const u8* p=get_blob(c,&n);
        if(c->bad||n>ch->credit||n>WINDOW-ch->in_n){disconnect(c,2,"too much data");return;}
        ch->credit-=n;s_move(ch->in+ch->in_n,p,n);ch->in_n+=n;
        if(ch->kind==KIND_NONE)consumed(c,ch,ch->in_n);
    }else if(type==96)ch->eof_in=1;
    else if(type==97){channel_close(c,ch,0);api->mem_free(ch->in);ch->used=0;}
    /* What starts in a closed channel would never be ended. */
    else if(type==98&&!ch->sent_close){channel_request(c,ch);if(ch->sftp)ch->sftp->user=user;}
}

static void srv_client(u32 handle,const u8* peer){
    struct Conn* c=api->mem_alloc(sizeof(*c));struct UserInfo user;struct Channel list[CHANNELS];
    if(!c)return;
    s_zero(c,sizeof(*c));s_zero(list,sizeof(list));
    c->h=handle;c->peer=peer;c->started=api->uptime_ms();
    if(!seed(&c->rng)&&!handshake(c)&&!authenticate(c,&user)){
        while(!c->dead){
            /* Wait for the client only when no program has anything to say. */
            int busy=0,type;
            for(int i=0;i<CHANNELS;i++)if(list[i].used)busy|=channel_pump(c,&list[i]);
            while((type=next_packet(c,busy?0:10))>0){message(c,list,type,&user);if(c->dead)break;busy=1;
                /* Answer SFTP requests as they come in: reads are pipelined. */
                for(int i=0;i<CHANNELS;i++)if(list[i].used)(void)channel_pump(c,&list[i]);}
        }
        for(int i=0;i<CHANNELS;i++)if(list[i].used){channel_stop(&list[i]);api->mem_free(list[i].in);}
        srv_log(peer,"disconnected: ",user.name);
    }
    s_zero(c,sizeof(*c));api->mem_free(c);
}
void app_main(const struct KernelApi* a){
    api=a;srv_name="SSHD";u16 port=22;
    if(!srv_command("SSHD - SSH server: remote shell, commands and SFTP file transfer",&port))return;
    int rc=host_key();
    if(rc){srv_log(0,rc==-2?"this processor has no hardware random numbers (RDRAND)":rc==-3?"cannot save the server key (needs an administrator)":"the server key " HOST_KEY_FILE " is unreadable or damaged",0);return;}
    fingerprint();srv_run(port);
}
