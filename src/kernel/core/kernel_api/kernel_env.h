/* Environment variables (KernelApi.env_control, env_api.h). A set is one block
   "NAME=VALUE\0NAME=VALUE\0" that never changes: programs share it, and a change
   makes a new one. Included by kernel_api.c. */
#include "env_api.h"
struct EnvBlock { int uses; usize size; char text[]; };
#define ENV_TOTAL_MAX 65536U
static struct EnvBlock* g_env_system;      /* 0: empty */
static struct EnvBlock g_env_empty={1,0};
static void env_keep(struct EnvBlock* e) { if(e)e->uses++; }
static void env_drop(struct EnvBlock* e) { if(e&&--e->uses==0)kernel_api_mem_free(e); }
static usize env_length(const char* s,usize max) { usize n=0;while(n<max&&s[n])n++;return n; }
/* The offset of a variable, or the size of the block. */
static usize env_find(const struct EnvBlock* e,const char* name) {
    usize at=0;
    while(at<e->size) {
        usize i=0;
        while(name[i]&&e->text[at+i]==name[i])i++;
        if(!name[i]&&e->text[at+i]=='=')return at;
        while(e->text[at])at++;
        at++;
    }
    return at;
}
static int env_name_ok(const char* s) {
    usize n=env_length(s,ENV_NAME_MAX);
    if(!n||n==ENV_NAME_MAX||(s[0]>='0'&&s[0]<='9'))return 0;
    for(usize i=0;i<n;i++) {
        char c=s[i];
        if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_'))return 0;
    }
    return 1;
}
/* A copy of e without name, and with name=value at its end if value is given. */
static struct EnvBlock* env_change(const struct EnvBlock* e,const char* name,const char* value) {
    usize at=env_find(e,name),old=at<e->size?env_length(e->text+at,e->size-at)+1:0;
    usize n=env_length(name,ENV_NAME_MAX),v=value?env_length(value,ENV_VALUE_MAX):0;
    usize size=e->size-old+(value?n+v+2:0);
    struct EnvBlock* out=size>ENV_TOTAL_MAX?0:kernel_api_mem_alloc(sizeof(*out)+size);
    if(!out)return 0;
    out->uses=1;out->size=size;
    memory_copy(out->text,e->text,at);
    memory_copy(out->text+at,e->text+at+old,e->size-at-old);
    if(value) {
        char* to=out->text+size-(n+v+2);
        memory_copy(to,name,n);to[n]='=';memory_copy(to+n+1,value,v);to[n+1+v]=0;
    }
    return out;
}
static int api_env_control(u32 operation,void* data,usize size) {
    struct EnvRequest* r=data;
    struct KernelProcess* p=current_process_record();
    if(!r||size<sizeof(*r)||r->size!=sizeof(*r)||!p)return ENV_INVALID;
    struct EnvBlock* e=p->env?p->env:g_env_system?g_env_system:&g_env_empty;
    struct EnvBlock* made;
    if(operation==ENV_LIST) {
        usize at=0;
        for(u32 i=0;at<e->size&&i<r->index;i++)at+=env_length(e->text+at,e->size-at)+1;
        if(at>=e->size)return ENV_NONE;
        usize n=0;
        while(e->text[at+n]!='='&&n+1<ENV_NAME_MAX){r->name[n]=e->text[at+n];n++;}
        r->name[n]=0;string_copy(r->value,e->text+at+n+1,ENV_VALUE_MAX);
        return 0;
    }
    if(operation==ENV_CLEAR){env_drop(p->env);env_keep(&g_env_empty);p->env=&g_env_empty;return 0;}
    if(operation==ENV_RESET){env_drop(p->env);p->env=0;return 0;}
    if(operation==ENV_PUBLISH) {
        u32 uid,groups;
        if(!users_identity(&uid,&groups)||!(groups&1U))return ENV_PERMISSION;
        env_keep(e);env_drop(g_env_system);g_env_system=e;
        env_drop(p->env);p->env=0;
        return 0;
    }
    if(!env_name_ok(r->name))return ENV_INVALID;
    if(operation==ENV_GET) {
        usize at=env_find(e,r->name);
        if(at>=e->size)return ENV_NONE;
        string_copy(r->value,e->text+at+env_length(r->name,ENV_NAME_MAX)+1,ENV_VALUE_MAX);
        return 0;
    }
    if(operation!=ENV_SET&&operation!=ENV_UNSET)return ENV_INVALID;
    if(operation==ENV_SET&&env_length(r->value,ENV_VALUE_MAX)==ENV_VALUE_MAX)return ENV_INVALID;
    made=env_change(e,r->name,operation==ENV_SET?r->value:0);
    if(!made)return ENV_FULL;
    env_drop(p->env);p->env=made;
    return 0;
}
