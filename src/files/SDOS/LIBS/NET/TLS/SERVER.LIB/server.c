#include "tls_server.h"
#include "bearssl.h"
#include <stddef.h>
#include <string.h>

static void erase(void* p,usize n){volatile u8* d=p;while(n--)*d++=0;}
static void sha256(const void* p,usize n,u8 out[32]){br_sha256_context h;br_sha256_init(&h);br_sha256_update(&h,p,n);br_sha256_out(&h,out);erase(&h,sizeof(h));}
static int same(const void* a,const void* b,usize n){const u8* p=a;const u8* q=b;u8 d=0;while(n--)d|=*p++^*q++;return !d;}

/* Small checked DER writer. Nested containers are built backwards; no ASN.1
   input from the network is used in certificate generation. */
struct Der {u8 data[SDOS_TLS_CERT_MAX];u32 at;int failed;};
static void bytes(struct Der* d,const void* p,u32 n){if(n>d->at){d->failed=1;return;}d->at-=n;memcpy(d->data+d->at,p,n);}
static void byte(struct Der* d,u8 b){bytes(d,&b,1);}
static void tag(struct Der* d,u8 t,u32 end){
    u32 n=end-d->at;if(n>=256){byte(d,(u8)n);byte(d,(u8)(n>>8));byte(d,0x82);}
    else if(n>=128){byte(d,(u8)n);byte(d,0x81);}else byte(d,(u8)n);
    byte(d,t);
}
static void value(struct Der* d,u8 t,const void* p,u32 n){u32 end=d->at;bytes(d,p,n);tag(d,t,end);}
static void algorithm(struct Der* d){static const u8 a[]={0x30,0x0a,0x06,0x08,0x2a,0x86,0x48,0xce,0x3d,0x04,0x03,0x02};bytes(d,a,sizeof(a));}
static void name(struct Der* d){u32 end=d->at;value(d,0x0c,"ROUTERSPOT",10);static const u8 oid[]={0x06,0x03,0x55,0x04,0x03};bytes(d,oid,sizeof(oid));tag(d,0x30,end);tag(d,0x31,end);tag(d,0x30,end);}
static int certificate(struct TlsServerIdentity* id){
    br_ec_private_key key={BR_EC_secp256r1,id->key,sizeof(id->key)};
    br_ec_public_key pub;u8 point[65],digest[32],signature[80];
    const br_ec_impl* ec=&br_ec_all_m15;
    if(br_ec_compute_pub(ec,&pub,point,&key)!=65)return -1;
    struct Der d;memset(&d,0,sizeof(d));d.at=sizeof(d.data);
    u32 end=d.at,extensions=d.at;
    /* SAN iPAddress, critical digitalSignature, serverAuth, CA=false. */
    u32 ext=d.at;value(&d,0x87,id->address,4);tag(&d,0x30,ext);tag(&d,0x04,ext);
    static const u8 san[]={0x06,0x03,0x55,0x1d,0x11};bytes(&d,san,sizeof(san));tag(&d,0x30,ext);
    static const u8 usage[]={0x30,0x0e,0x06,0x03,0x55,0x1d,0x0f,0x01,0x01,0xff,0x04,0x04,0x03,0x02,0x07,0x80};
    static const u8 eku[]={0x30,0x13,0x06,0x03,0x55,0x1d,0x25,0x04,0x0c,0x30,0x0a,0x06,0x08,0x2b,0x06,0x01,0x05,0x05,0x07,0x03,0x01};
    static const u8 basic[]={0x30,0x0c,0x06,0x03,0x55,0x1d,0x13,0x01,0x01,0xff,0x04,0x02,0x30,0};
    bytes(&d,usage,sizeof(usage));bytes(&d,eku,sizeof(eku));bytes(&d,basic,sizeof(basic));tag(&d,0x30,extensions);tag(&d,0xa3,extensions);
    u32 spki=d.at;bytes(&d,point,sizeof(point));byte(&d,0);tag(&d,0x03,spki);
    static const u8 ec_alg[]={0x30,0x13,0x06,0x07,0x2a,0x86,0x48,0xce,0x3d,0x02,0x01,0x06,0x08,0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07};
    bytes(&d,ec_alg,sizeof(ec_alg));tag(&d,0x30,spki);name(&d);
    u32 validity=d.at;value(&d,0x17,"491231235959Z",13);value(&d,0x17,"200101000000Z",13);tag(&d,0x30,validity);
    name(&d);algorithm(&d);value(&d,0x02,id->serial,sizeof(id->serial));
    static const u8 version[]={0xa0,0x03,0x02,0x01,0x02};bytes(&d,version,sizeof(version));tag(&d,0x30,end);
    if(d.failed)return -1;
    u32 tbs=sizeof(d.data)-d.at;u8 body[SDOS_TLS_CERT_MAX];memcpy(body,d.data+d.at,tbs);
    sha256(body,tbs,digest);usize siglen=br_ecdsa_i31_sign_asn1(ec,&br_sha256_vtable,digest,&key,signature);
    if(!siglen||siglen>sizeof(signature)){erase(body,sizeof(body));return -1;}
    d.at=sizeof(d.data);end=d.at;bytes(&d,signature,(u32)siglen);byte(&d,0);tag(&d,0x03,end);algorithm(&d);bytes(&d,body,tbs);tag(&d,0x30,end);
    int rc=-1;
    if(!d.failed){id->certificate_length=sizeof(d.data)-d.at;memset(id->certificate,0,sizeof(id->certificate));memcpy(id->certificate,d.data+d.at,id->certificate_length);rc=0;}
    erase(body,sizeof(body));erase(&d,sizeof(d));erase(signature,sizeof(signature));erase(digest,sizeof(digest));return rc;
}
static void seal(struct TlsServerIdentity* id){sha256(id,offsetof(struct TlsServerIdentity,checksum),id->checksum);}
static int identity(struct TlsServerIdentity* id,const u8 address[4],tls_server_random_fn random){
    if(!id||!address||!random)return -1;
    memset(id,0,sizeof(*id));u8 entropy[48];br_hmac_drbg_context rng;
    if(random(entropy,sizeof(entropy))){erase(entropy,sizeof(entropy));return -1;}
    br_hmac_drbg_init(&rng,&br_sha256_vtable,entropy,sizeof(entropy));erase(entropy,sizeof(entropy));
    id->size=sizeof(*id);id->version=SDOS_TLS_SERVER_VERSION;memcpy(id->address,address,4);
    br_ec_private_key sk;int rc=-1;
    if(br_ec_keygen((const br_prng_class**)&rng,&br_ec_all_m15,&sk,id->key,BR_EC_secp256r1)!=32)goto done;
    br_hmac_drbg_generate(&rng,id->serial,sizeof(id->serial));id->serial[0]=(id->serial[0]&0x3f)|0x40;
    if(certificate(id))goto done;
    seal(id);rc=0;
done:erase(&rng,sizeof(rng));erase(&sk,sizeof(sk));if(rc)erase(id,sizeof(*id));return rc;
}
static int validate(const struct TlsServerIdentity* id){
    if(!id||id->size!=sizeof(*id)||id->version!=SDOS_TLS_SERVER_VERSION||!id->certificate_length||id->certificate_length>sizeof(id->certificate))return -1;
    u8 hash[32];sha256(id,offsetof(struct TlsServerIdentity,checksum),hash);int ok=same(hash,id->checksum,32);erase(hash,sizeof(hash));if(!ok)return -1;
    struct TlsServerIdentity copy=*id;
    int rc=certificate(&copy)||copy.certificate_length!=id->certificate_length||!same(copy.certificate,id->certificate,id->certificate_length)?-1:0;
    erase(&copy,sizeof(copy));return rc;
}
static int readdress(struct TlsServerIdentity* id,const u8 address[4]){
    if(!address||validate(id))return -1;
    memcpy(id->address,address,4);if(certificate(id))return -1;seal(id);return 0;
}
struct Server {
    const struct KernelApi* api;
    br_ssl_server_context ssl;
    br_x509_certificate chain;
    br_ec_private_key key;
    struct TlsServerIdentity identity;
    u8 buffer[BR_SSL_BUFSIZE_BIDI];
};
static void destroy(void* context){struct Server* s=context;if(s){const struct KernelApi* api=s->api;erase(s,sizeof(*s));api->mem_free(s);}}
static void* open_server(const struct KernelApi* api,const struct TlsServerIdentity* id,tls_server_random_fn random){
    if(!api||!api->mem_alloc||!api->mem_free||!id||id->size!=sizeof(*id)||!random)return 0;
    /* Full identity validation happens on load, not on every attacker-triggered SYN. */
    if(!id->certificate_length||id->certificate_length>SDOS_TLS_CERT_MAX)return 0;
    u8 seed[48];if(random(seed,sizeof(seed)))return 0;
    struct Server* s=api->mem_alloc(sizeof(*s));if(!s){erase(seed,sizeof(seed));return 0;}
    memset(s,0,sizeof(*s));s->api=api;s->identity=*id;
    s->chain.data=s->identity.certificate;s->chain.data_len=id->certificate_length;
    s->key.curve=BR_EC_secp256r1;s->key.x=s->identity.key;s->key.xlen=32;
    br_ssl_server_init_minf2g(&s->ssl,&s->chain,1,&s->key);
    br_ssl_engine_add_flags(&s->ssl.eng,BR_OPT_NO_RENEGOTIATION);
    static const char* protocols[]={"http/1.1"};br_ssl_engine_set_protocol_names(&s->ssl.eng,protocols,1);
    br_ssl_engine_set_buffer(&s->ssl.eng,s->buffer,sizeof(s->buffer),1);
    br_ssl_engine_inject_entropy(&s->ssl.eng,seed,sizeof(seed));erase(seed,sizeof(seed));
    if(!br_ssl_server_reset(&s->ssl)){destroy(s);return 0;}return s;
}
static u32 state(void* context){return context?br_ssl_engine_current_state(&((struct Server*)context)->ssl.eng):TLS_SERVER_CLOSED;}
/* BearSSL flags differ from the stable exported flags. */
static u32 flags(void* context){u32 s=state(context),v=0;if(s&BR_SSL_CLOSED)v|=TLS_SERVER_CLOSED;if(s&BR_SSL_RECVREC)v|=TLS_SERVER_RECV_RECORD;if(s&BR_SSL_SENDREC)v|=TLS_SERVER_SEND_RECORD;if(s&BR_SSL_RECVAPP)v|=TLS_SERVER_RECV_APP;if(s&BR_SSL_SENDAPP)v|=TLS_SERVER_SEND_APP;return v;}
static u32 receive_capacity(void* context){if(!context)return 0;size_t n;br_ssl_engine_recvrec_buf(&((struct Server*)context)->ssl.eng,&n);return (u32)n;}
static u32 receive_record(void* context,const void* data,u32 n){if(!context||!data)return 0;br_ssl_engine_context* e=&((struct Server*)context)->ssl.eng;size_t room;u8* p=br_ssl_engine_recvrec_buf(e,&room);if(n>room)n=(u32)room;if(n){memcpy(p,data,n);br_ssl_engine_recvrec_ack(e,n);}return n;}
static u32 send_record(void* context,void* data,u32 n){if(!context||!data)return 0;br_ssl_engine_context* e=&((struct Server*)context)->ssl.eng;size_t room;u8* p=br_ssl_engine_sendrec_buf(e,&room);if(n>room)n=(u32)room;if(n){memcpy(data,p,n);br_ssl_engine_sendrec_ack(e,n);}return n;}
static u32 receive_app(void* context,void* data,u32 n){if(!context||!data)return 0;br_ssl_engine_context* e=&((struct Server*)context)->ssl.eng;size_t room;u8* p=br_ssl_engine_recvapp_buf(e,&room);if(n>room)n=(u32)room;if(n){memcpy(data,p,n);br_ssl_engine_recvapp_ack(e,n);}return n;}
static u32 send_app(void* context,const void* data,u32 n){if(!context||!data)return 0;br_ssl_engine_context* e=&((struct Server*)context)->ssl.eng;size_t room;u8* p=br_ssl_engine_sendapp_buf(e,&room);if(n>room)n=(u32)room;if(n){memcpy(p,data,n);br_ssl_engine_sendapp_ack(e,n);}return n;}
static void flush(void* context){if(context)br_ssl_engine_flush(&((struct Server*)context)->ssl.eng,0);}
static void close_server(void* context){if(context)br_ssl_engine_close(&((struct Server*)context)->ssl.eng);}
static int error(void* context){return context?br_ssl_engine_last_error(&((struct Server*)context)->ssl.eng):-1;}
static void fingerprint(const struct TlsServerIdentity* id,u8 out[32]){if(id&&id->certificate_length<=SDOS_TLS_CERT_MAX)sha256(id->certificate,id->certificate_length,out);else memset(out,0,32);}
static const struct TlsServerApi api={sizeof(api),SDOS_TLS_SERVER_VERSION,identity,validate,readdress,open_server,destroy,flags,receive_capacity,receive_record,send_record,receive_app,send_app,flush,close_server,error,fingerprint};
const struct TlsServerApi* tls_server_api(void){return &api;}
