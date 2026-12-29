/* SSH packets, key exchange and encryption (RFC 4253, 5656, 8731, 5647).
   All cryptography comes from BearSSL. Every failure ends the connection. */
#include "bearssl.h"
#include "server_common.h"

#define PACKET_MAX 65536U
#define IN_CAP (4U*PACKET_MAX)
#define SSH_DISCONNECT 1
#define SSH_IGNORE 2
#define SSH_UNIMPLEMENTED 3
#define SSH_DEBUG 4
#define SSH_SERVICE_REQUEST 5
#define SSH_SERVICE_ACCEPT 6
#define SSH_KEXINIT 20
#define SSH_NEWKEYS 21
#define SSH_ECDH_INIT 30
#define SSH_ECDH_REPLY 31
static const char server_version[]="SSH-2.0-SDOS_1.0";

enum {CIPHER_NONE,CIPHER_CTR,CIPHER_GCM};
struct Direction {
    int cipher,etm;
    u32 seq;
    u8 iv[16];
    br_aes_ct64_ctrcbc_keys ctr;
    br_aes_ct64_ctr_keys gcm_keys;
    br_gcm_context gcm;
    br_hmac_key_context mac;
};
struct Conn {
    u32 h;
    const u8* peer;
    int dead,strict,keyed;               /* keyed: the first key exchange is done */
    u32 started;
    br_hmac_drbg_context rng;
    u8 session[32];
    char version[256];
    struct Direction rx,tx;
    /* Input: raw bytes, decrypted in place packet by packet. */
    usize in_start,in_end,in_used;
    int head_done;
    u8* p;usize n;                       /* payload of the current packet */
    usize at;int bad;                    /* reader position in it */
    usize out_n;                         /* payload being built at out+5 */
    u8 in[IN_CAP],out[PACKET_MAX+256];
};
static u8 host_secret[32],host_public[65];

/* ---- payload reader and writer --------------------------------------- */
static u32 be32(const u8* p){return (u32)p[0]<<24|(u32)p[1]<<16|(u32)p[2]<<8|p[3];}
static void put_be32(u8* p,u32 v){p[0]=(u8)(v>>24);p[1]=(u8)(v>>16);p[2]=(u8)(v>>8);p[3]=(u8)v;}
static u8 get_u8(struct Conn* c){if(c->at>=c->n){c->bad=1;return 0;}return c->p[c->at++];}
static u32 get_u32(struct Conn* c){if(c->at>c->n||c->n-c->at<4){c->bad=1;c->at=c->n;return 0;}c->at+=4;return be32(c->p+c->at-4);}
static const u8* get_blob(struct Conn* c,u32* n){
    *n=get_u32(c);
    if(c->bad||*n>c->n-c->at){c->bad=1;*n=0;return c->p;}
    c->at+=*n;return c->p+c->at-*n;
}
/* As a C string; names with a zero byte or too long are refused. */
static int get_text(struct Conn* c,char* out,usize cap){
    u32 n;const u8* b=get_blob(c,&n);out[0]=0;
    if(c->bad||n>=cap)return -1;
    for(u32 i=0;i<n;i++)if(!b[i])return -1;
    s_move(out,b,n);out[n]=0;return 0;
}
static void put_raw(struct Conn* c,const void* p,usize n){
    if(n>PACKET_MAX-c->out_n){c->dead=1;return;}
    s_move(c->out+5+c->out_n,p,n);c->out_n+=n;
}
static void put_u8(struct Conn* c,u8 v){put_raw(c,&v,1);}
static void put_u32(struct Conn* c,u32 v){u8 b[4];put_be32(b,v);put_raw(c,b,4);}
static void put_blob(struct Conn* c,const void* p,usize n){put_u32(c,(u32)n);put_raw(c,p,n);}
static void put_text(struct Conn* c,const char* s){put_blob(c,s,s_len(s));}
static void begin(struct Conn* c,u8 type){c->out_n=0;put_u8(c,type);}

/* ---- packets --------------------------------------------------------- */
static void packet_mac(struct Direction* d,const u8* p,usize n,u8 out[32]){
    br_hmac_context h;u8 seq[4];put_be32(seq,d->seq);
    br_hmac_init(&h,&d->mac,0);br_hmac_update(&h,seq,4);br_hmac_update(&h,p,n);br_hmac_out(&h,out);
}
static void gcm_packet(struct Direction* d,int encrypt,u8* p,usize n){
    br_gcm_reset(&d->gcm,d->iv,12);br_gcm_aad_inject(&d->gcm,p,4);br_gcm_flip(&d->gcm);
    br_gcm_run(&d->gcm,encrypt,p+4,n);
    for(int i=11;i>=4;i--)if(++d->iv[i])break;
}
static void send_packet(struct Conn* c){
    struct Direction* d=&c->tx;
    if(c->dead)return;
    usize block=d->cipher?16:8,covered=1+c->out_n+(d->etm||d->cipher==CIPHER_GCM?0:4);
    usize pad=block-covered%block;if(pad<4)pad+=block;
    usize length=1+c->out_n+pad,total=4+length;
    put_be32(c->out,(u32)length);c->out[4]=(u8)pad;
    br_hmac_drbg_generate(&c->rng,c->out+5+c->out_n,pad);
    if(d->cipher==CIPHER_GCM){
        gcm_packet(d,1,c->out,length);br_gcm_get_tag(&d->gcm,c->out+total);total+=16;
    }else if(d->cipher==CIPHER_CTR){
        if(d->etm){br_aes_ct64_ctrcbc_ctr(&d->ctr,d->iv,c->out+4,length);packet_mac(d,c->out,total,c->out+total);}
        else{packet_mac(d,c->out,total,c->out+total);br_aes_ct64_ctrcbc_ctr(&d->ctr,d->iv,c->out,total);}
        total+=32;
    }
    /* A repeated sequence number would break the encryption. */
    if(!++d->seq||net_send(c->h,c->out,total))c->dead=1;
}
static void disconnect(struct Conn* c,u32 code,const char* why){
    if(c->dead)return;
    begin(c,SSH_DISCONNECT);put_u32(c,code);put_text(c,why);put_text(c,"");send_packet(c);c->dead=1;
}
static int mac_ok(const u8* a,const u8* b){u8 d=0;for(int i=0;i<32;i++)d|=a[i]^b[i];return !d;}
/* 1: a packet is in c->p/c->n; 0: more input needed. */
static int parse_packet(struct Conn* c){
    struct Direction* d=&c->rx;
    c->in_start+=c->in_used;c->in_used=0;c->n=c->at=0;c->bad=0;
    if(c->in_start==c->in_end)c->in_start=c->in_end=0;
    else if(c->in_start>IN_CAP/2){
        s_move(c->in,c->in+c->in_start,c->in_end-c->in_start);c->in_end-=c->in_start;c->in_start=0;
    }
    u8* p=c->in+c->in_start;usize have=c->in_end-c->in_start,tag=d->cipher==CIPHER_GCM?16:d->cipher?32:0;
    int plain_length=!d->cipher||d->etm||d->cipher==CIPHER_GCM;
    if(have<(plain_length?4U:16U))return 0;
    if(!plain_length&&!c->head_done){br_aes_ct64_ctrcbc_ctr(&d->ctr,d->iv,p,16);c->head_done=1;}
    usize length=be32(p),block=d->cipher?16:8,covered=length+(d->etm||d->cipher==CIPHER_GCM?0:4);
    if(length<8||length>PACKET_MAX||covered%block){disconnect(c,2,"bad packet length");return 0;}
    if(have<4+length+tag)return 0;
    u8 mac[32];
    if(d->cipher==CIPHER_GCM){
        gcm_packet(d,0,p,length);
        if(!br_gcm_check_tag(&d->gcm,p+4+length)){disconnect(c,5,"corrupted packet");return 0;}
    }else if(d->cipher==CIPHER_CTR){
        if(d->etm){
            packet_mac(d,p,4+length,mac);
            if(!mac_ok(mac,p+4+length)){disconnect(c,5,"corrupted packet");return 0;}
            br_aes_ct64_ctrcbc_ctr(&d->ctr,d->iv,p+4,length);
        }else{
            br_aes_ct64_ctrcbc_ctr(&d->ctr,d->iv,p+16,length-12);
            packet_mac(d,p,4+length,mac);
            if(!mac_ok(mac,p+4+length)){disconnect(c,5,"corrupted packet");return 0;}
        }
    }
    c->head_done=0;c->in_used=4+length+tag;
    usize pad=p[4];
    if(pad<4||pad+2>length){disconnect(c,2,"bad padding");return 0;}
    if(!++d->seq){disconnect(c,2,"too many packets");return 0;}
    c->p=p+5;c->n=length-pad-1;return 1;
}
/* Message type, 0 when nothing arrived in time, -1 when the connection ended. */
static int next_packet(struct Conn* c,u32 timeout){
    for(;;){
        if(c->dead)return -1;
        if(parse_packet(c)){
            int type=get_u8(c);
            if(c->strict&&!c->keyed&&(type<SSH_KEXINIT||type>49)){disconnect(c,2,"unexpected message during key exchange");return -1;}
            if(type==SSH_DISCONNECT){c->dead=1;return -1;}
            if(type==SSH_IGNORE||type==SSH_DEBUG||type==SSH_UNIMPLEMENTED)continue;
            return type;
        }
        if(c->dead)return -1;
        usize got;int rc=net_recv(c->h,c->in+c->in_end,IN_CAP-c->in_end,&got,timeout);
        if(rc==2)return 0;
        if(rc){c->dead=1;return -1;}
        c->in_end+=got;
    }
}

/* ---- key exchange ---------------------------------------------------- */
static const char kex_names[]="curve25519-sha256,curve25519-sha256@libssh.org,ecdh-sha2-nistp256,kex-strict-s-v00@openssh.com";
static const char cipher_names[]="aes256-gcm@openssh.com,aes128-gcm@openssh.com,aes256-ctr,aes128-ctr";
static const char mac_names[]="hmac-sha2-256-etm@openssh.com,hmac-sha2-256";
static int listed(const char* list,usize n,const char* name,usize len){
    for(usize i=0;i<n;){
        usize e=i;while(e<n&&list[e]!=',')e++;
        if(e-i==len){usize k=0;while(k<len&&list[i+k]==name[k])k++;if(k==len)return 1;}
        i=e+1;
    }
    return 0;
}
/* The client's first choice that the server knows too. */
static int choose(struct Conn* c,const char* ours,char* out,usize cap){
    u32 n;const char* list=(const char*)get_blob(c,&n);out[0]=0;
    for(u32 i=0;i<n;){
        u32 e=i;while(e<n&&list[e]!=',')e++;
        if(e>i&&e-i<cap&&listed(ours,s_len(ours),list+i,e-i)){s_move(out,list+i,e-i);out[e-i]=0;return 0;}
        i=e+1;
    }
    return -1;
}
static void hash_u32(br_sha256_context* h,u32 v){u8 b[4];put_be32(b,v);br_sha256_update(h,b,4);}
static void hash_blob(br_sha256_context* h,const void* p,usize n){hash_u32(h,(u32)n);br_sha256_update(h,p,n);}
/* Unsigned big-endian number as an SSH mpint; returns the encoded size. */
static usize mpint(u8* out,const u8* v,usize n){
    while(n&&!*v){v++;n--;}
    usize extra=n&&(*v&0x80);put_be32(out,(u32)(n+extra));out[4]=0;s_move(out+4+extra,v,n);return 4+extra+n;
}
static void derive(const u8* k,usize kn,const u8 h[32],const u8 session[32],char letter,u8* out,usize n){
    br_sha256_context x;u8 block[32];
    br_sha256_init(&x);br_sha256_update(&x,k,kn);br_sha256_update(&x,h,32);
    br_sha256_update(&x,&letter,1);br_sha256_update(&x,session,32);br_sha256_out(&x,block);
    s_move(out,block,n<32?n:32);s_zero(block,sizeof(block));   /* no key here is longer */
}
struct Suite {char cipher[32],mac[32];};
static void set_keys(struct Direction* d,const struct Suite* s,const u8* k,usize kn,const u8 h[32],const u8 session[32],const char* letters){
    u8 key[32],mac[32];
    derive(k,kn,h,session,letters[0],d->iv,16);derive(k,kn,h,session,letters[1],key,32);derive(k,kn,h,session,letters[2],mac,32);
    usize size=s->cipher[3]=='2'?32:16;
    d->cipher=s_eq(s->cipher+6,"-gcm@openssh.com")?CIPHER_GCM:CIPHER_CTR;
    if(d->cipher==CIPHER_GCM){
        d->etm=0;br_aes_ct64_ctr_init(&d->gcm_keys,key,size);
#ifdef SDOS_X86_64
        br_gcm_init(&d->gcm,&d->gcm_keys.vtable,br_ghash_ctmul64);
#else
        br_gcm_init(&d->gcm,&d->gcm_keys.vtable,br_ghash_ctmul32);
#endif
    }else{
        d->etm=!s_eq(s->mac,"hmac-sha2-256");
        br_aes_ct64_ctrcbc_init(&d->ctr,key,size);br_hmac_key_init(&d->mac,&br_sha256_vtable,mac,32);
    }
    s_zero(key,sizeof(key));s_zero(mac,sizeof(mac));
}
static void send_kexinit(struct Conn* c){
    u8 cookie[16];br_hmac_drbg_generate(&c->rng,cookie,16);
    begin(c,SSH_KEXINIT);put_raw(c,cookie,16);
    put_text(c,kex_names);put_text(c,"ecdsa-sha2-nistp256");
    put_text(c,cipher_names);put_text(c,cipher_names);put_text(c,mac_names);put_text(c,mac_names);
    put_text(c,"none");put_text(c,"none");put_text(c,"");put_text(c,"");put_u8(c,0);put_u32(c,0);
}
static usize host_blob(u8* out){           /* 104 bytes */
    static const char type[]="ecdsa-sha2-nistp256",curve[]="nistp256";
    put_be32(out,19);s_move(out+4,type,19);put_be32(out+23,8);s_move(out+27,curve,8);
    put_be32(out+35,65);s_move(out+39,host_public,65);return 104;
}
/* The client's KEXINIT is the current packet. ours: the server's, already
   sent (first exchange); otherwise it is sent here (the client renews keys). */
static int key_exchange(struct Conn* c,u8* ours,usize ours_n){
    u8* mine=0;u8* theirs=0;int rc=-1;usize theirs_n=c->n;
    char kex[48],host[32],first_kex[48],none[8];struct Suite in,out;
    u8 secret[32],shared[65],server_point[65],k[40],h[32],hash[32],raw[64];
    if(theirs_n>8192||!(theirs=api->mem_alloc(theirs_n)))goto done;
    s_move(theirs,c->p,theirs_n);
    if(c->n<17){disconnect(c,2,"bad key exchange");goto done;}
    c->at=17;
    u32 list_n;usize mark=c->at;const char* list=(const char*)get_blob(c,&list_n);
    if(!c->keyed&&listed(list,list_n,"kex-strict-c-v00@openssh.com",28))c->strict=1;
    usize e=0;while(e<list_n&&e+1<sizeof(first_kex)&&list[e]!=','){first_kex[e]=list[e];e++;}
    first_kex[e]=0;c->at=mark;
    if(choose(c,"curve25519-sha256,curve25519-sha256@libssh.org,ecdh-sha2-nistp256",kex,sizeof(kex))||
       choose(c,"ecdsa-sha2-nistp256",host,sizeof(host))||choose(c,cipher_names,in.cipher,sizeof(in.cipher))||
       choose(c,cipher_names,out.cipher,sizeof(out.cipher))){disconnect(c,3,"no common algorithm");goto done;}
    int need_in=s_eq(in.cipher+6,"-ctr"),need_out=s_eq(out.cipher+6,"-ctr");
    if((choose(c,mac_names,in.mac,sizeof(in.mac))&&need_in)||(choose(c,mac_names,out.mac,sizeof(out.mac))&&need_out)||
       choose(c,"none",none,sizeof(none))||choose(c,"none",none,sizeof(none))){disconnect(c,3,"no common algorithm");goto done;}
    u32 skip;(void)get_blob(c,&skip);(void)get_blob(c,&skip);
    int guess=get_u8(c)&&!(s_eq(first_kex,kex));
    if(c->bad){disconnect(c,2,"bad key exchange");goto done;}
    /* Strict key exchange: KEXINIT must be the very first packet. */
    if(c->strict&&!c->keyed&&c->rx.seq!=1){disconnect(c,2,"unexpected message before key exchange");goto done;}
    if(!ours){
        send_kexinit(c);ours_n=c->out_n;mine=api->mem_alloc(ours_n);if(!mine)goto done;
        s_move(mine,c->out+5,ours_n);ours=mine;send_packet(c);
    }
    int type;
    do{
        while(!(type=next_packet(c,1000)))if(api->uptime_ms()-c->started>120000U&&!c->keyed){disconnect(c,2,"timeout");goto done;}
        if(type<0)goto done;
    }while(guess&&guess--);
    if(type!=SSH_ECDH_INIT){disconnect(c,2,"unexpected message during key exchange");goto done;}
    /* Ephemeral key, shared secret. */
    int x25519=!s_eq(kex,"ecdh-sha2-nistp256");
    const br_ec_impl* ec=x25519?&br_ec_c25519_m31:&br_ec_p256_m31;int curve=x25519?BR_EC_curve25519:BR_EC_secp256r1;
    usize point_n=x25519?32:65;u32 peer_n;const u8* peer=get_blob(c,&peer_n);
    br_ec_private_key sk;br_ec_public_key pk;
    if(c->bad||peer_n!=point_n||br_ec_keygen(&c->rng.vtable,ec,&sk,secret,curve)!=32||
       br_ec_compute_pub(ec,&pk,server_point,&sk)!=point_n){disconnect(c,3,"bad key exchange value");goto done;}
    u8 client_point[65];s_move(client_point,peer,point_n);s_move(shared,peer,point_n);
    if(!ec->mul(shared,point_n,secret,32,curve)){disconnect(c,3,"bad key exchange value");goto done;}
    const u8* x=x25519?shared:shared+1;u8 any=0;for(int i=0;i<32;i++)any|=x[i];
    if(!any){disconnect(c,3,"bad key exchange value");goto done;}
    usize kn=mpint(k,x,32);
    u8 blob[104];usize blob_n=host_blob(blob);
    br_sha256_context s;br_sha256_init(&s);
    hash_blob(&s,c->version,s_len(c->version));hash_blob(&s,server_version,sizeof(server_version)-1);
    hash_blob(&s,theirs,theirs_n);hash_blob(&s,ours,ours_n);hash_blob(&s,blob,blob_n);
    hash_blob(&s,client_point,point_n);hash_blob(&s,server_point,point_n);br_sha256_update(&s,k,kn);br_sha256_out(&s,h);
    if(!c->keyed)s_move(c->session,h,32);
    br_sha256_init(&s);br_sha256_update(&s,h,32);br_sha256_out(&s,hash);
    br_ec_private_key host_key={BR_EC_secp256r1,host_secret,32};
    if(br_ecdsa_i31_sign_raw(&br_ec_p256_m31,&br_sha256_vtable,hash,&host_key,raw)!=64){disconnect(c,3,"cannot sign");goto done;}
    u8 numbers[80];usize rn=mpint(numbers,raw,32);rn+=mpint(numbers+rn,raw+32,32);
    begin(c,SSH_ECDH_REPLY);put_blob(c,blob,blob_n);put_blob(c,server_point,point_n);
    put_u32(c,(u32)(4+19+4+rn));put_text(c,"ecdsa-sha2-nistp256");put_blob(c,numbers,rn);send_packet(c);
    begin(c,SSH_NEWKEYS);send_packet(c);
    set_keys(&c->tx,&out,k,kn,h,c->session,"BDF");if(c->strict)c->tx.seq=0;
    while(!(type=next_packet(c,1000)))if(api->uptime_ms()-c->started>120000U&&!c->keyed){disconnect(c,2,"timeout");goto done;}
    if(type!=SSH_NEWKEYS){disconnect(c,2,"expected NEWKEYS");goto done;}
    set_keys(&c->rx,&in,k,kn,h,c->session,"ACE");if(c->strict)c->rx.seq=0;
    c->keyed=1;rc=c->dead?-1:0;
done:
    s_zero(secret,sizeof(secret));s_zero(shared,sizeof(shared));s_zero(k,sizeof(k));
    if(theirs)api->mem_free(theirs);
    if(mine)api->mem_free(mine);
    if(rc)c->dead=1;
    return rc;
}
/* Version lines, then the first key exchange. */
static int handshake(struct Conn* c){
    if(net_send(c->h,server_version,sizeof(server_version)-1)||net_send(c->h,"\r\n",2))return -1;
    usize n=0;
    for(;;){
        usize got;int rc=net_recv(c->h,c->in+c->in_end,1,&got,1000);
        if(api->uptime_ms()-c->started>30000U||(rc&&rc!=2))return -1;
        if(rc||!got)continue;
        char ch=(char)c->in[c->in_end];
        if(ch=='\n')break;
        if(n+1>=sizeof(c->version))return -1;
        c->version[n++]=ch;
    }
    if(n&&c->version[n-1]=='\r')n--;
    c->version[n]=0;
    static const char want[]="SSH-2.0-";for(int i=0;i<8;i++)if(c->version[i]!=want[i])return -1;
    send_kexinit(c);usize ours_n=c->out_n;u8* ours=api->mem_alloc(ours_n);if(!ours)return -1;
    s_move(ours,c->out+5,ours_n);send_packet(c);
    int type;while(!(type=next_packet(c,1000)))if(api->uptime_ms()-c->started>30000U)c->dead=1;
    int rc=type==SSH_KEXINIT?key_exchange(c,ours,ours_n):-1;
    api->mem_free(ours);return rc;
}
