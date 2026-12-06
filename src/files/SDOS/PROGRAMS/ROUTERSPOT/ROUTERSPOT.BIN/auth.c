#include "http.h"
/* Reuse the tested SHA-256/HMAC primitives, with a bounded PBKDF2 work queue. */
#include "../../../../../kernel/core/users/password.c"
static struct { struct Sha inner,outer; u8 u[32],result[32]; u32 round,rounds; } kdf;
void rs_kdf_clear(void){rs_zero(&kdf,sizeof(kdf));}
void rs_kdf_start(const char* password,const u8 salt[16],u32 rounds){
    rs_kdf_clear();u8 key[64]={0},pad[64],first[20];u32 n=(u32)rs_len(password);
    if(n>64){struct Sha s=start();add(&s,(const u8*)password,n);finish(&s,key);rs_zero(&s,sizeof(s));}
    else rs_copy(key,password,n);
    kdf.inner=start();kdf.outer=start();
    for(u32 i=0;i<64;i++)pad[i]=key[i]^0x36;
    add(&kdf.inner,pad,64);
    for(u32 i=0;i<64;i++)pad[i]=key[i]^0x5c;
    add(&kdf.outer,pad,64);rs_copy(first,salt,16);first[16]=first[17]=first[18]=0;first[19]=1;
    hmac(&kdf.inner,&kdf.outer,first,20,kdf.u);rs_copy(kdf.result,kdf.u,32);
    kdf.round=1;kdf.rounds=rounds?rounds:1;
    rs_zero(key,sizeof(key));rs_zero(pad,sizeof(pad));rs_zero(first,sizeof(first));
}
int rs_kdf_step(u32 budget,u8 out[32]){
    if(!kdf.round)return -1;
    while(budget--&&kdf.round<kdf.rounds){hmac(&kdf.inner,&kdf.outer,kdf.u,32,kdf.u);for(u32 i=0;i<32;i++)kdf.result[i]^=kdf.u[i];kdf.round++;}
    if(kdf.round<kdf.rounds)return 0;
    rs_copy(out,kdf.result,32);rs_kdf_clear();return 1;
}
static int same_client(const u8 ip[4],u32 peer,const struct RsClient* c){return peer==c->peer&&rs_constant(ip,c->ip,4);}
struct RsSession* rs_session(struct RsApp* a,struct RsClient* c,const char* token){
    if(rs_len(token)!=64)return 0;
    for(int i=0;i<RS_SESSIONS;i++){
        struct RsSession* s=&a->sessions[i];
        if(s->active&&(u32)(a->now-s->created)>=RS_SESSION_MS)rs_zero(s,sizeof(*s));
        if(s->active&&s->secure==(u32)rs_secure(c)&&same_client(s->ip,s->peer,c)&&rs_constant(s->token,token,64))return s;
    }
    return 0;
}
struct RsSession* rs_preauth(struct RsApp* a,struct RsClient* c,const char* token){
    if(rs_len(token)!=64)return 0;
    for(int i=0;i<RS_SESSIONS;i++){
        struct RsSession* s=&a->preauth[i];
        if(s->active&&(u32)(a->now-s->created)>=RS_SESSION_MS)rs_zero(s,sizeof(*s));
        if(s->active&&s->secure==(u32)rs_secure(c)&&same_client(s->ip,s->peer,c)&&rs_constant(s->token,token,64))return s;
    }
    return 0;
}
struct RsSession* rs_preauth_issue(struct RsApp* a,struct RsClient* c){
    struct RsSession* selected=0;
    for(int i=0;i<RS_SESSIONS;i++){
        struct RsSession* s=&a->preauth[i];
        if(s->active&&(u32)(a->now-s->created)>=RS_SESSION_MS)rs_zero(s,sizeof(*s));
        if(s->active&&s->secure==(u32)rs_secure(c)&&same_client(s->ip,s->peer,c)){if(!a->settings.setup_complete)rs_setup_sync(a,s);return s;}
        if(!s->active&&!selected)selected=s;
    }
    if(!selected)return 0;
    if(rs_hex_random(selected->token)||rs_hex_random(selected->csrf)){rs_zero(selected,sizeof(*selected));return 0;}
    selected->active=1;selected->created=a->now;selected->peer=c->peer;selected->draft=a->settings;selected->secure=(u32)rs_secure(c);
    if(!a->settings.setup_complete)rs_setup_sync(a,selected);
    rs_copy(selected->ip,c->ip,4);return selected;
}
static int rate_allow(struct RsApp* a,struct RsClient* c){
    if(a->login_seen&&(u32)(a->now-a->last_login)<1000)return 0;
    struct RsRate* selected=0;
    for(int i=0;i<RS_SESSIONS;i++){
        struct RsRate* r=&a->rates[i];
        if(r->active&&(u32)(a->now-r->started)>=60000)rs_zero(r,sizeof(*r));
        if(r->active&&same_client(r->ip,r->peer,c)){selected=r;break;}
        if(!r->active&&!selected)selected=r;
    }
    if(!selected||selected->count>=5)return 0;
    if(!selected->active){selected->active=1;selected->started=a->now;selected->peer=c->peer;rs_copy(selected->ip,c->ip,4);}
    selected->count++;a->last_login=a->now;a->login_seen=1;return 1;
}
void rs_auth_start(struct RsApp* a,struct RsClient* c,const char* password){
    rs_auth_named(a,c,"admin",password);
}
void rs_auth_named(struct RsApp* a,struct RsClient* c,const char* name,const char* password){
    if(a->auth_slot>=0||!rate_allow(a,c)){rs_reply(c,429,"text/plain","Login rate limit. Try again later.\n",0);return;}
    a->auth_kind=0;a->auth_slot=(int)(c-a->clients);a->auth_generation=c->generation;c->auth_wait=1;c->auth_started=a->now;
    a->auth_admin=rs_admin_index(&a->settings,name);
    rs_kdf_start(password,a->auth_admin>0?a->settings.admins[a->auth_admin-1].salt:a->salt,a->settings.kdf_rounds);
}
int rs_setup_start(struct RsApp* a,struct RsClient* c,const struct RsSettings* settings,const char* password){
    if(a->settings.setup_complete||a->auth_slot>=0||a->auth_pre<0||a->auth_pre>=RS_SESSIONS||
       !a->preauth[a->auth_pre].active||a->preauth[a->auth_pre].wizard_stage!=1||!rate_allow(a,c))return -1;
    a->pending=*settings;if(rs_random(a->pending.salt,16)){rs_zero(&a->pending,sizeof(a->pending));return -1;}
    a->auth_kind=1;a->auth_slot=(int)(c-a->clients);a->auth_generation=c->generation;a->auth_started=a->now;
    rs_string(a->auth_token,sizeof(a->auth_token),a->preauth[a->auth_pre].token);
    rs_kdf_start(password,a->pending.salt,RS_KDF_ROUNDS);
    rs_reply(c,303,"text/plain","Saving password.\n","Location: /\r\n");return 0;
}
int rs_setup_busy(const struct RsApp* a,const struct RsSession* pre){
    return a->auth_slot>=0&&(a->auth_kind==1||a->auth_kind==3)&&pre&&rs_equal(pre->token,a->auth_token);
}
int rs_setup_resume(struct RsApp* a,struct RsClient* c,struct RsSession* pre,const char* password){
    if(!a->setup_loaded||a->settings.setup_complete||a->auth_slot>=0||!rate_allow(a,c))return -1;
    a->pending=a->setup;a->auth_pre=(int)(pre-a->preauth);a->auth_kind=3;
    a->auth_slot=(int)(c-a->clients);a->auth_started=a->now;rs_string(a->auth_token,sizeof(a->auth_token),pre->token);
    rs_kdf_start(password,a->setup.salt,a->setup.kdf_rounds);
    rs_reply(c,303,"text/plain","Checking saved setup password.\n","Location: /\r\n");return 0;
}
static void setup_poll(struct RsApp* a){
    struct RsSession* pre=&a->preauth[a->auth_pre];u8 hash[32];
    if(!pre->active||!rs_equal(pre->token,a->auth_token)||a->settings.setup_complete||
       (u32)(a->now-pre->created)>=RS_SESSION_MS){
        rs_kdf_clear();rs_zero(&a->pending,sizeof(a->pending));rs_zero(a->auth_token,sizeof(a->auth_token));a->auth_slot=-1;return;
    }
    if((u32)(a->now-a->auth_started)>=180000){
        rs_string(pre->error,sizeof(pre->error),"Password saving timed out. Your saved steps are unchanged; please try Next again.");
        rs_kdf_clear();rs_zero(&a->pending,sizeof(a->pending));rs_zero(a->auth_token,sizeof(a->auth_token));a->auth_slot=-1;return;
    }
    int rc=rs_kdf_step(512,hash);if(!rc)return;a->auth_slot=-1;
    if(rc<0)rs_string(pre->error,sizeof(pre->error),"Password checking is unavailable. Please try again.");
    else if(a->auth_kind==3){
        if(!rs_constant(hash,a->pending.hash,32))rs_string(pre->error,sizeof(pre->error),"The administrator password does not match. Please try again.");
        else{pre->setup_authorized=1;pre->has_form=0;rs_zero(&pre->form,sizeof(pre->form));pre->error[0]=0;rs_setup_sync(a,pre);pre->created=a->now;}
    }else{
        a->pending.kdf_rounds=RS_KDF_ROUNDS;rs_copy(a->pending.hash,hash,32);
        if(rs_setup_save(a,pre,&a->pending,a->stock.mode_locked?3:2))
            rs_string(pre->error,sizeof(pre->error),"The administrator password could not be saved to disk. Check storage, then try Next again.");
        else pre->setup_authorized=1;
    }
    rs_zero(hash,sizeof(hash));rs_zero(&a->pending,sizeof(a->pending));rs_zero(a->auth_token,sizeof(a->auth_token));
}
int rs_admin_start(struct RsApp* a,struct RsClient* c,int id,const char* name,const char* password){
    if(id<0||id>RS_ADMINS||a->auth_slot>=0||!rate_allow(a,c))return -1;
    a->pending=a->settings;a->auth_admin=id;
    u8* salt=id?a->pending.admins[id-1].salt:a->pending.salt;
    if(id&&rs_string(a->pending.admins[id-1].name,sizeof(a->pending.admins[id-1].name),name))return -1;
    if(rs_random(salt,16)){rs_zero(&a->pending,sizeof(a->pending));return -1;}
    a->auth_kind=2;a->auth_slot=(int)(c-a->clients);a->auth_generation=c->generation;c->auth_wait=1;c->auth_started=a->now;
    rs_kdf_start(password,salt,RS_KDF_ROUNDS);return 0;
}
void rs_auth_poll(struct RsApp* a){
    if(a->auth_slot<0)return;
    if(a->auth_kind==1||a->auth_kind==3){setup_poll(a);return;}
    struct RsClient* c=&a->clients[a->auth_slot];
    if(!c->state||c->generation!=a->auth_generation){rs_kdf_clear();rs_zero(&a->pending,sizeof(a->pending));a->auth_slot=-1;return;}
    if((u32)(a->now-c->auth_started)>=180000){
        rs_kdf_clear();rs_zero(&a->pending,sizeof(a->pending));a->auth_slot=-1;c->auth_wait=0;c->created=a->now;
        rs_reply(c,503,"text/plain","Password verification deadline reached. Retry on the local console.\n",0);return;
    }
    u8 hash[32];int progress=rs_kdf_step(512,hash);if(!progress)return;
    a->auth_slot=-1;c->auth_wait=0;c->created=a->now;
    if(progress<0){rs_reply(c,503,"text/plain","Password verification unavailable.\n",0);return;}
    if(a->auth_kind==2){
        int id=a->auth_admin;rs_copy(id?a->pending.admins[id-1].hash:a->pending.hash,hash,32);rs_zero(hash,sizeof(hash));
        int rc=rs_settings_install(a,&a->pending);rs_zero(&a->pending,sizeof(a->pending));
        if(rc){rs_reply(c,503,"text/plain","Administrator change was not saved.\n",0);return;}
        for(int i=0;i<RS_SESSIONS;i++)if(a->sessions[i].admin_id==(u32)id)rs_zero(&a->sessions[i],sizeof(a->sessions[i]));
        rs_reply(c,303,"text/plain","Administrator saved. Changed account sessions were signed out.\n","Location: /admins\r\n");return;
    }
    const u8* expected=a->auth_admin>0?a->settings.admins[a->auth_admin-1].hash:a->password_hash;
    int ok=rs_constant(hash,expected,32)&&a->auth_admin>=0;rs_zero(hash,sizeof(hash));
    if(!ok){rs_reply(c,401,"text/plain","Login failed.\n",0);return;}
    struct RsSession* s=0;
    for(int i=0;i<RS_SESSIONS;i++){
        struct RsSession* candidate=&a->sessions[i];
        if(candidate->active&&(same_client(candidate->ip,candidate->peer,c)||(u32)(a->now-candidate->created)>=RS_SESSION_MS))rs_zero(candidate,sizeof(*candidate));
        if(!candidate->active&&!s)s=candidate;
    }
    if(!s){rs_reply(c,503,"text/plain","Session capacity reached.\n",0);return;}
    if(rs_hex_random(s->token)||rs_hex_random(s->csrf)){rs_zero(s,sizeof(*s));rs_reply(c,503,"text/plain","Secure entropy unavailable.\n",0);return;}
    s->active=1;s->created=a->now;s->peer=c->peer;s->admin_id=(u32)a->auth_admin;s->secure=(u32)rs_secure(c);rs_copy(s->ip,c->ip,4);
    char headers[256];struct RsText t={headers,0,sizeof(headers),0};
    rs_text(&t,"Location: /\r\n");rs_cookie_header(&t,c,0,s->token,600);
    rs_reply(c,303,"text/plain","Signed in.\n",headers);
}
