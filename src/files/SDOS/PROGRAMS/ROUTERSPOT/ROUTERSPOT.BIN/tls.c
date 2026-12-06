#include "routerspot.h"
#include "tls_server.h"

#define IDENTITY_FILE RS_DIRECTORY "/tls_identity.hex"
#define IDENTITY_TEXT (sizeof(struct TlsServerIdentity)*2+1)
struct RsTls {
    const struct TlsServerApi* api;
    int library;
    struct TlsServerIdentity identity;
};
int rs_secure(const struct RsClient* c){return c->local_port==443;}
const char* rs_cookie_name(const struct RsClient* c,int pre){return rs_secure(c)?(pre?"__Host-RSPRE":"__Host-RS"):(pre?"RSP":"RS");}
void rs_cookie_header(struct RsText* t,const struct RsClient* c,int pre,const char* token,u32 age){
    rs_text(t,"Set-Cookie: ");rs_text(t,rs_cookie_name(c,pre));rs_text(t,"=");rs_text(t,token);
    rs_text(t,"; Path=/; HttpOnly; SameSite=Strict; Max-Age=");rs_number(t,age);
    if(rs_secure(c))rs_text(t,"; Secure");rs_text(t,"\r\n");
}
int rs_host_ok(const struct RsApp* a,const struct RsClient* c,const char* host){
    char value[32];struct RsText t={value,0,sizeof(value),0};rs_text(&t,a->host);rs_text(&t,rs_secure(c)?":443":":80");
    return rs_equal(host,a->host)||(!t.error&&rs_equal(host,value));
}
int rs_origin_ok(const struct RsApp* a,const struct RsClient* c,const char* origin,int ref){
    const char* scheme=rs_secure(c)?"https://":"http://";usize n=rs_len(scheme);
    if(rs_len(origin)<n||!rs_constant(origin,scheme,n))return 0;
    const char* p=origin+n;char host[64];u32 used=0;
    while(*p&&*p!='/'&&*p!='?'&&*p!='#'){if(used+1>=sizeof(host))return 0;host[used++]=*p++;}host[used]=0;
    return rs_host_ok(a,c,host)&&(ref||!*p);
}
static int save(struct RsApp* a){
    char* text=a->api->mem_alloc(IDENTITY_TEXT);if(!text)return -1;
    struct RsText t={text,0,IDENTITY_TEXT,0};rs_hex(&t,(const u8*)&a->tls->identity,sizeof(a->tls->identity));
    int rc=t.error?-1:rs_store_write(a->api,IDENTITY_FILE,text);rs_zero(text,IDENTITY_TEXT);a->api->mem_free(text);return rc;
}
static int read_identity(struct RsApp* a,const char* path){
    char* text=a->api->mem_alloc(IDENTITY_TEXT);if(!text)return -1;
    int rc=rs_store_read(a->api,path,text,IDENTITY_TEXT);
    if(!rc&&(rs_unhex(text,(u8*)&a->tls->identity,sizeof(a->tls->identity))||a->tls->api->validate(&a->tls->identity)))rc=-1;
    rs_zero(text,IDENTITY_TEXT);a->api->mem_free(text);return rc;
}
int rs_tls_init(struct RsApp* a){
    if(a->tls)return 0;
    struct RsTls* tls=a->api->mem_alloc(sizeof(*tls));if(!tls)return -1;rs_zero(tls,sizeof(*tls));a->tls=tls;
    tls->library=a->api->lib_open(SDOS_TLS_SERVER_LIBRARY);if(tls->library<=0)goto fail;
    const struct TlsServerApi* (*get)(void)=(const struct TlsServerApi*(*)(void))a->api->lib_get_export(tls->library,"tls_server_api");
    if(!get)goto fail;tls->api=get();
    if(!tls->api||tls->api->size!=sizeof(*tls->api)||tls->api->version!=SDOS_TLS_SERVER_VERSION)goto fail;
    const struct TlsServerApi* t=tls->api;
    if(!t->identity||!t->validate||!t->readdress||!t->open||!t->destroy||!t->state||
       !t->receive_capacity||!t->receive_record||!t->send_record||!t->receive_app||
       !t->send_app||!t->flush||!t->close||!t->error)goto fail;
    int rc=read_identity(a,IDENTITY_FILE);if(!rc)return 0;
    int backup=read_identity(a,IDENTITY_FILE ".prev");
    if(!backup){
        /* Keep the validated backup intact during recovery. Otherwise a later
           rotation could rename a corrupt primary over the only good key. */
        if(rc!=1&&a->api->fs_delete_file(IDENTITY_FILE))goto fail;
        if(save(a))goto fail;return 0;
    }
    /* Never silently replace a corrupt committed identity with a new key. */
    if(rc!=1||backup!=1)goto fail;
    if(tls->api->identity(&tls->identity,a->settings.address,rs_random)||save(a))goto fail;
    return 0;
fail:rs_tls_cleanup(a);return -1;
}
int rs_tls_address(struct RsApp* a){
    if(!a->tls)return 0; /* HTTP-only host fixtures do not load libraries. */
    if(!rs_constant(a->tls->identity.address,a->address,4)){
        struct TlsServerIdentity old=a->tls->identity;
        int rc=a->tls->api->readdress(&a->tls->identity,a->address)||save(a)?-1:0;
        if(rc)a->tls->identity=old;rs_zero(&old,sizeof(old));if(rc)return rc;
    }
    if(a->tls->api->fingerprint&&a->api->print){
        u8 digest[32];char text[65];struct RsText t={text,0,sizeof(text),0};
        a->tls->api->fingerprint(&a->tls->identity,digest);rs_hex(&t,digest,sizeof(digest));
        a->api->print("HTTPS certificate SHA-256: ");a->api->print(text);a->api->print("\n");rs_zero(digest,sizeof(digest));
    }
    return 0;
}
void rs_client_reset(struct RsApp* a,struct RsClient* c){
    if(c->tls&&a->tls)a->tls->api->destroy(c->tls);rs_zero(c,sizeof(*c));
}
void rs_clients_reset(struct RsApp* a){for(u32 i=0;i<RS_CLIENTS;i++)rs_client_reset(a,&a->clients[i]);}
void rs_tls_cleanup(struct RsApp* a){
    if(!a->tls)return;rs_clients_reset(a);struct RsTls* tls=a->tls;int library=tls->library;
    rs_zero(tls,sizeof(*tls));a->api->mem_free(tls);a->tls=0;if(library>0)a->api->lib_close(library);
}
int rs_tls_accept(struct RsApp* a,struct RsClient* c){
    if(!a->tls)return -1;u32 active=0;
    for(u32 i=0;i<RS_CLIENTS;i++)if(a->clients[i].tls)active++;
    if(active>=4)return -1;
    c->tls=a->tls->api->open(a->api,&a->tls->identity,rs_random);return c->tls?0:-1;
}
u32 rs_tls_capacity(struct RsApp* a,struct RsClient* c){return c->tls&&a->tls?a->tls->api->receive_capacity(c->tls):0;}
u32 rs_tls_receive(struct RsApp* a,struct RsClient* c,const u8* data,u32 n){
    if(!c->tls||!a->tls)return 0;u32 total=0;
    /* An input packet may contain a record header followed by its payload. */
    for(u32 i=0;i<4&&total<n;i++){u32 used=a->tls->api->receive_record(c->tls,data+total,n-total);total+=used;if(!used)break;}
    return total;
}
u32 rs_tls_send(struct RsApp* a,struct RsClient* c,u8* data,u32 n){return a->tls->api->send_record(c->tls,data,n);}
int rs_tls_poll(struct RsApp* a,struct RsClient* c){
    const struct TlsServerApi* t=a->tls->api;u32 state=t->state(c->tls);
    if(state&(TLS_SERVER_RECV_APP|TLS_SERVER_SEND_APP))c->tls_ready=1;
    if(state&TLS_SERVER_CLOSED)return 1;
    if(!c->tls_ready&&(u32)(a->now-c->created)>=15000)return -1;
    if(state&TLS_SERVER_RECV_APP){
        if(c->answered||c->auth_wait){u8 discard[256];t->receive_app(c->tls,discard,sizeof(discard));rs_zero(discard,sizeof(discard));}
        else{
            u32 n=t->receive_app(c->tls,c->request+c->rx_length,RS_REQUEST-c->rx_length);
            c->rx_length+=n;c->request[c->rx_length]=0;rs_http(a,c);
            if(!c->answered&&!c->auth_wait&&c->rx_length==RS_REQUEST)rs_reply(c,413,"text/plain","Request too large.\n",0);
        }
    }
    if(c->answered&&!c->tls_closing){
        if(c->response_offset<c->response_length){
            u32 n=c->response_length-c->response_offset;if(n>2048)n=2048;
            c->response_offset+=t->send_app(c->tls,c->response+c->response_offset,n);t->flush(c->tls);
        }else if(!(t->state(c->tls)&TLS_SERVER_SEND_RECORD)&&!c->flight_flags){c->tls_closing=1;t->close(c->tls);}
    }
    if(c->peer_fin&&!c->answered&&!c->auth_wait){
        if(c->tls_ready)rs_reply(c,400,"text/plain","Incomplete request.\n",0);else return -1;
    }
    state=t->state(c->tls);
    return (state&TLS_SERVER_CLOSED)||(c->tls_closing&&!(state&TLS_SERVER_SEND_RECORD)&&!c->flight_flags)?1:0;
}
