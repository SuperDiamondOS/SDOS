#include "../users/rights.h"
#include "volume.h"
#include "fat32.h"
#include "users.h"
#include "kernel_api.h"
#include "fs_dispatch.h"

#define PATH_CAP 1024U
#define JSON_CAP 16384U
#define RULE_MAX 64U
#ifndef RECORD_MAX                      /* volume_test.sh fills a smaller one */
#define RECORD_MAX 16384U
#endif
#define LINK_BUCKETS 1024U
#define LINK_HOPS 32U
#define META_DIR "/__sdos_vol__"
#define LEGACY_DIR "/sdos_vol"
#define DIRECTORY_MAX 1024U
struct Rule { u32 id; u8 kind; signed char right[3]; };   /* read, write, ring0 */
static const char* const right_names[3]={"read","write","ring0"};
/* What one file says, while it is read. */
struct Parsed {
    char path[PATH_CAP],target[PATH_CAP];
    struct Rule rules[RULE_MAX];
    usize rule_count;
    int link;
};
/* The same, no larger than it has to be: the strings and rules follow it. Links are found by
   their path (same_path) and by the folder they are in (same_parent). */
struct Record {
    struct Record *next,*same_path,*same_parent;
    const char *path,*target,*source;
    const struct Rule* rules;
    usize rule_count,path_length,parent_length;
    u32 path_hash,parent_hash;
    int link,directory;
};
struct Cache {
    struct Record *records,*links;              /* rules; symbolic links */
    struct Record** buckets;                    /* LINK_BUCKETS by path, as many by folder */
    usize directories,count,link_count;
    u32 serial;                                 /* where to look for a free name for the next link */
    int loaded,loading,error;
};
static struct Cache cache[FS_MAX_MOUNTS];
void volume_mount_changed(usize index){if(index<FS_MAX_MOUNTS)cache[index].loaded=0;}
static int initialized,virtual_permissions=1;
extern int users_in_recovery(void) __attribute__((weak));
extern int users_app_link(const char* path) __attribute__((weak));
static int recovery(void){return users_in_recovery&&users_in_recovery();}
static usize len(const char* s){usize n=0;while(s[n])n++;return n;}
static char lower(char c){return c>='A'&&c<='Z'?c+32:c;}
static int equal(const char* a,const char* b){while(*a&&lower(*a)==lower(*b)){a++;b++;}return lower(*a)==lower(*b);}
static int prefix(const char* a,const char* b){while(*b)if(lower(*a++)!=lower(*b++))return 0;return !*a||*a=='/';}
static int copy(char* d,const char* s,usize cap){if(!d||!s||!cap)return -1;usize n=len(s);if(n>=cap)return -1;for(usize i=0;i<=n;i++)d[i]=s[i];return 0;}
static int join(char* d,const char* a,const char* b){usize n=len(a);if(n==1&&*a=='/')n=0;if(n+len(b)>=PATH_CAP)return -1;for(usize i=0;i<n;i++)d[i]=a[i];return copy(d+n,b,PATH_CAP-n);}
static void number(char* p,u32 v){char digits[11];int n=0;do{digits[n++]=(char)('0'+v%10);v/=10;}while(v);while(n)*p++=digits[--n];*p=0;}
static void release(struct Record* p){while(p){struct Record* next=p->next;kernel_api_mem_free(p);p=next;}}
#define HASH_START 2166136261U
static u32 hash_more(u32 h,char c){return (h^(u8)lower(c))*16777619U;}
static u32 hash_of(const char* s,usize n){u32 h=HASH_START;for(usize i=0;i<n;i++)h=hash_more(h,s[i]);return h;}
static int same(const char* a,const char* b,usize n){for(usize i=0;i<n;i++)if(lower(a[i])!=lower(b[i]))return 0;return 1;}
static struct Record* record_new(const struct Parsed* from,const char* source,int directory){
    usize rules=from->rule_count*sizeof(struct Rule),a=len(from->path)+1,b=len(from->target)+1,c=len(source)+1;
    struct Record* r=kernel_api_mem_alloc(sizeof(*r)+rules+a+b+c);if(!r)return 0;
    *r=(struct Record){0};struct Rule* q=(struct Rule*)(r+1);char* text=(char*)q+rules;
    for(usize i=0;i<from->rule_count;i++)q[i]=from->rules[i];
    copy(text,from->path,a);copy(text+a,from->target,b);copy(text+a+b,source,c);
    r->rules=q;r->path=text;r->target=text+a;r->source=text+a+b;
    r->rule_count=from->rule_count;r->link=from->link;r->directory=directory;r->path_length=a-1;
    usize n=a-1;while(n>1&&text[n-1]!='/')n--;if(n>1)n--;
    r->parent_length=n;r->path_hash=hash_of(text,a-1);r->parent_hash=hash_of(text,n);return r;
}
static void link_add(struct Cache* c,struct Record* r){
    struct Record **path=&c->buckets[r->path_hash%LINK_BUCKETS],**parent=&c->buckets[LINK_BUCKETS+r->parent_hash%LINK_BUCKETS];
    r->next=c->links;c->links=r;r->same_path=*path;*path=r;r->same_parent=*parent;*parent=r;c->count++;c->link_count++;
}
static void link_remove(struct Cache* c,struct Record* r){
    struct Record** p=&c->links;while(*p!=r)p=&(*p)->next;*p=r->next;
    p=&c->buckets[r->path_hash%LINK_BUCKETS];while(*p!=r)p=&(*p)->same_path;*p=r->same_path;
    p=&c->buckets[LINK_BUCKETS+r->parent_hash%LINK_BUCKETS];while(*p!=r)p=&(*p)->same_parent;*p=r->same_parent;
    c->count--;c->link_count--;kernel_api_mem_free(r);
}
static struct Record* link_at(const struct Cache* c,const char* path,usize n,u32 hash){
    if(!c->link_count)return 0;
    for(struct Record* r=c->buckets[hash%LINK_BUCKETS];r;r=r->same_path)if(r->path_hash==hash&&r->path_length==n&&same(r->path,path,n))return r;
    return 0;
}
static struct Record* link_find(const struct Cache* c,const char* path){usize n=len(path);return c->link_count?link_at(c,path,n,hash_of(path,n)):0;}
/* The first link on the way to path; path itself only with last. */
static struct Record* link_on(const struct Cache* c,const char* path,int last){
    if(!c->link_count)return 0;
    u32 h=HASH_START;
    for(usize i=0;;i++){
        if(i&&(!path[i]||path[i]=='/')&&(path[i]||last)){struct Record* r=link_at(c,path,i,h);if(r)return r;}
        if(!path[i])return 0;
        h=hash_more(h,path[i]);
    }
}
static int root_path(usize index,char* path){struct FsMountInfo m;if(!fat32_get_mount_info(index,&m))return -1;return copy(path,m.mount_path,PATH_CAP);}
static int raw_read(const char* path,char* data,usize cap){usize n=0,size=0;users_fs_internal(1);int rc=fat32_get_file_size(path,&size)||size>=cap||fat32_read_file(path,data,cap-1,&n);users_fs_internal(-1);if(rc)return -1;data[n]=0;return 0;}
static int raw_read_known(const char* path,usize size,char* data,usize cap){usize n=0;if(size>=cap)return -1;users_fs_internal(1);int rc=fat32_read_file(path,data,cap-1,&n);users_fs_internal(-1);if(rc)return -1;data[n]=0;return 0;}
static int raw_write(const char* path,const char* text){users_fs_internal(1);int rc=fat32_write_file(path,text,len(text));users_fs_internal(-1);volume_note_write(path);return rc;}
static int raw_dir(const char* path){users_fs_internal(1);int rc=fat32_is_dir(path);users_fs_internal(-1);return rc;}
static int raw_mkdir(const char* path){
    u32 errors=fat32_read_errors();users_fs_internal(1);int exists=fat32_is_dir(path);
    int rc=errors!=fat32_read_errors()?-1:exists?0:fat32_mkdir(path);users_fs_internal(-1);
    if(!exists)volume_note_write(path);
    return rc;
}
static int metadata_root(usize volume,char* out,int* legacy){
    char root[PATH_CAP],old[PATH_CAP];u32 errors=fat32_read_errors();
    if(root_path(volume,root)||join(out,root,META_DIR)||join(old,root,LEGACY_DIR))return -1;
    users_fs_internal(1);
    int modern=fat32_is_dir(out),previous=fat32_is_dir(old);
    int invalid=(!modern&&fat32_is_file(out))||(!previous&&fat32_is_file(old));
    users_fs_internal(-1);
    if(invalid||(modern&&previous)||errors!=fat32_read_errors())return -1;
    *legacy=previous;
    return previous?copy(out,old,PATH_CAP):0;
}

/* Small strict JSON reader. Unknown fields, duplicate rules and malformed data
   are rejected so a typo cannot silently broaden an access rule. */
struct Json { const char* p; int error; };
static void ws(struct Json* j){while(*j->p==' '||*j->p=='\t'||*j->p=='\r'||*j->p=='\n')j->p++;}
static int take(struct Json* j,char c){ws(j);if(*j->p!=c){j->error=1;return 0;}j->p++;return 1;}
static int peek(struct Json* j,char c){ws(j);return *j->p==c;}
static void string(struct Json* j,char* out,usize cap){usize n=0;if(!take(j,'"')){out[0]=0;return;}while(*j->p&&*j->p!='"'){
    char c=*j->p++;if(c=='\\'){c=*j->p++;if(c!='/'&&c!='\\'&&c!='"'){j->error=1;break;}}
    if((u8)c<32||n+1>=cap){j->error=1;break;}out[n++]=c;
}out[n]=0;take(j,'"');}
static int tri(struct Json* j){ws(j);const char* word=*j->p=='t'?"true":*j->p=='f'?"false":"null";int value=*word=='t'?1:*word=='f'?0:-1;
    while(*word){if(*j->p!=*word){j->error=1;return -1;}j->p++;word++;}return value;}
static int id_number(const char* s,u32* out){u32 n=0;if(!*s)return -1;while(*s){u32 d=(u8)*s++-'0';if(d>9||n>(0xffffffffU-d)/10U)return -1;n=n*10+d;}*out=n;return 0;}
static void rights(struct Json* j,struct Rule* r){int seen=0;r->right[0]=r->right[1]=r->right[2]=-1;take(j,'{');while(!peek(j,'}')&&!j->error){
    if(seen)take(j,',');char key[16];string(j,key,sizeof(key));take(j,':');int which=0;while(which<3&&!equal(key,right_names[which]))which++;
    if(which==3||(seen&(1<<which))){j->error=1;break;}seen|=1<<which;r->right[which]=(signed char)tri(j);
}take(j,'}');}
static void rule(struct Json* j,struct Parsed* r,u8 kind,u32 id){
    if(r->rule_count>=RULE_MAX){j->error=1;return;}
    for(usize i=0;i<r->rule_count;i++)if(r->rules[i].kind==kind&&r->rules[i].id==id){j->error=1;return;}
    struct Rule* q=&r->rules[r->rule_count++];q->kind=kind;q->id=id;rights(j,q);
}
static int normalize_local(const char* p){
    if(*p!='/')return 0;
    for(const char* s=p;*s;s++)if(*s=='\\'||*s=='"'||(u8)*s<32||*s==':')return 0;
    const char* s=p+1;while(*s){const char* start=s;while(*s&&*s!='/')s++;usize n=(usize)(s-start);
        if(!n||(n==1&&start[0]=='.')||(n==2&&start[0]=='.'&&start[1]=='.')||start[n-1]==' '||start[n-1]=='.')return 0;
        if(*s++==0)break;if(!*s)return 0;
    }return 1;
}
static int parse(const char* text,struct Parsed* r,int link,const char* expected){
    struct Json j={text,0};int seen=0;r->link=link;r->rule_count=0;r->path[0]=r->target[0]=0;
    take(&j,'{');while(!peek(&j,'}')&&!j.error){if(seen)take(&j,',');char key[32];string(&j,key,sizeof(key));take(&j,':');
        int bit=equal(key,"path")?1:equal(key,"target")?2:equal(key,"everyone")?4:equal(key,"uid")?8:(equal(key,"guid")||equal(key,"gid"))?16:0;
        if(!bit||(seen&bit)||(link&&bit>2)||(!link&&bit==2)){j.error=1;break;}seen|=bit;
        if(bit==1)string(&j,r->path,sizeof(r->path));else if(bit==2)string(&j,r->target,sizeof(r->target));else if(bit==4)rule(&j,r,0,0);
        else {int first=1;take(&j,'{');while(!peek(&j,'}')&&!j.error){if(!first)take(&j,',');first=0;char id[16];u32 value=0;string(&j,id,sizeof(id));if(id_number(id,&value))j.error=1;take(&j,':');rule(&j,r,bit==8?1:2,value);}take(&j,'}');}
    }take(&j,'}');ws(&j);
    if(expected){
        if((seen&1)&&!equal(r->path,expected))return -1;
        if(copy(r->path,expected,sizeof(r->path)))return -1;
    }else if(!(seen&1))return -1;
    if(*j.p||!normalize_local(r->path)||(link&&(!(seen&2)||!*r->target||equal(r->path,"/"))))return -1;
    for(const char* p=r->target;*p;p++)if(*p=='"'||*p=='\\'||(u8)*p<32)return -1;
    return j.error?-1:0;
}
static struct Record* rule_find(const struct Cache* c,const char* path){for(struct Record* r=c->records;r;r=r->next)if(equal(r->path,path))return r;return 0;}
struct ScanDir {struct ScanDir* next;char path[PATH_CAP],local[PATH_CAP];};
static int scan_records(const char* base,int kind,int legacy,char* text,struct Parsed* parsed,struct Cache* c){
    struct ScanDir* pending=kernel_api_mem_alloc(sizeof(*pending));
    if(!pending)return -1;
    pending->next=0;copy(pending->path,base,PATH_CAP);copy(pending->local,"/",PATH_CAP);
    usize directories=1;int failed=0;
    while(pending&&!failed){
        struct ScanDir* dir=pending;pending=dir->next;struct FsDirEntry e;
        for(usize i=0;fat32_list_dir(dir->path,i,&e)>0;i++){
            if(equal(e.name,".")||equal(e.name,".."))continue;
            char suffix[FS_NAME_MAX+2],file[PATH_CAP],local[PATH_CAP];
            suffix[0]='/';if(copy(suffix+1,e.name,sizeof(suffix)-1)||join(file,dir->path,suffix)){failed=1;break;}
            if(e.is_directory){
                if(kind||legacy)continue;
                if(++directories>DIRECTORY_MAX||join(local,dir->local,suffix)||!normalize_local(local)){failed=1;break;}
                struct ScanDir* child=kernel_api_mem_alloc(sizeof(*child));
                if(!child){failed=1;break;}
                copy(child->path,file,PATH_CAP);copy(child->local,local,PATH_CAP);child->next=pending;pending=child;
                continue;
            }
            usize n=len(e.name);if(n<5||!equal(e.name+n-5,".json"))continue;
            if(c->count>=RECORD_MAX){failed=1;break;}
            const char* expected=0;int directory=1;
            if(!kind&&!legacy){
                directory=n==5;
                if(directory)copy(local,dir->local,sizeof(local));
                else {suffix[n-4]=0;if(join(local,dir->local,suffix)){failed=1;break;}}
                expected=local;
            }
            if(raw_read_known(file,e.size,text,JSON_CAP)||parse(text,parsed,kind,expected)){failed=1;break;}
            if(kind?link_find(c,parsed->path)!=0:rule_find(c,parsed->path)!=0){failed=1;break;}
            struct Record* r=record_new(parsed,file,directory);
            if(!r){failed=1;break;}
            if(kind)link_add(c,r);else {r->next=c->records;c->records=r;c->count++;}
        }
        kernel_api_mem_free(dir);
    }
    while(pending){struct ScanDir* next=pending->next;kernel_api_mem_free(pending);pending=next;}
    if(!kind)c->directories=directories;
    return failed?-1:0;
}
static int load(usize volume){
    if(volume>=FS_MAX_MOUNTS)return -1;struct Cache* c=&cache[volume];if(c->loaded)return c->error?-1:0;if(c->loading)return -1;
    c->loading=1;struct Cache fresh={0};int failed=0,legacy=0,io_failed=0;u32 errors=fat32_read_errors();char root[PATH_CAP],dir[PATH_CAP];
    char* text=kernel_api_mem_alloc(JSON_CAP);struct Parsed* parsed=kernel_api_mem_alloc(sizeof(*parsed));
    fresh.buckets=kernel_api_mem_alloc(2U*LINK_BUCKETS*sizeof(*fresh.buckets));
    if(fresh.buckets)for(usize i=0;i<2U*LINK_BUCKETS;i++)fresh.buckets[i]=0;
    if(!text||!parsed||!fresh.buckets||metadata_root(volume,root,&legacy)){failed=1;goto done;}
    users_fs_internal(1);
    for(int kind=0;kind<2&&!failed;kind++){
        if(join(dir,root,kind?"/links":"/perms")){failed=1;break;}
        if(!fat32_is_dir(dir))continue;
        if(scan_records(dir,kind,legacy,text,parsed,&fresh))failed=1;
    }
    users_fs_internal(-1);
done:
    /* A transient disk read still denies this access, but must not permanently
       poison the volume after the device recovers. Never use the partial set. */
    io_failed=fat32_read_errors()!=errors;
    if(io_failed)failed=1;
    if(text)kernel_api_mem_free(text);
    if(parsed)kernel_api_mem_free(parsed);
    release(c->records);release(c->links);if(c->buckets)kernel_api_mem_free(c->buckets);
    fresh.serial=(u32)fresh.link_count+1U;fresh.error=failed;fresh.loaded=!io_failed;*c=fresh;return failed?-1:0;
}
int volume_virtual_permissions(void){return virtual_permissions;}
int volume_is_metadata(const char* path){usize v;const char* p;return fs_dispatch_metadata(path)||(!fat32_path_volume(path,&v,&p)&&(prefix(p,META_DIR)||prefix(p,LEGACY_DIR)));}
void volume_note_write(const char* path){usize v;const char* p;if(!fat32_path_volume(path,&v,&p)&&(prefix(p,META_DIR)||prefix(p,LEGACY_DIR)))cache[v].loaded=0;}
#define NOBODY 0xffffffffU       /* no user has this number */
static int decision(const struct Record* r,u32 uid,u32 groups,int which){
    int everyone=-1,group_value=-1,group_seen=0;
    for(usize i=0;i<r->rule_count;i++){const struct Rule* q=&r->rules[i];int value=q->right[which];
        if(q->kind==1&&q->id==uid&&uid!=NOBODY)return value;
        if(q->kind==0)everyone=value;
        if(q->kind==2&&q->id<32&&(groups&(1U<<q->id))){group_seen=1;if(!value)group_value=0;else if(value>0&&group_value<0)group_value=1;}
    }return group_seen?group_value:everyone;
}
/* The most-specific non-null decision overrides inherited permissions. */
static int inherited(usize v,const char* local,u32 uid,u32 groups,int which,int result){
    usize longest=0;
    for(struct Record* r=cache[v].records;r;r=r->next)if(equal(local,r->path)||(r->directory&&(equal(r->path,"/")||prefix(local,r->path)))){
        int d=decision(r,uid,groups,which);usize n=len(r->path);if(d>=0&&n>=longest){longest=n;result=d;}
    }return result;
}
int volume_check(const char* path,u32 uid,u32 groups,int write){
    if(volume_is_metadata(path))return -1;
    if(groups&1U)return 0;usize v;const char* local;if(fat32_path_volume(path,&v,&local)||load(v))return -1;
    return inherited(v,local,uid,groups,write?1:0,0)?0:-1;
}
/* The rules of /dev/allow/NAME are kept on the system volume. Those of "/" do not count, and
   without any the answer is yes. */
int volume_device_right(u32 bit,u32 uid,u32 groups){
    usize longest=0;int result=1;
    if(load(0))return 0;
    for(struct Record* r=cache[0].records;r;r=r->next){
        if(!right_device(r->path)||(right_bit(r->path)!=bit&&!equal(r->path,"/dev")&&!equal(r->path,"/dev/allow")))continue;
        int d=decision(r,uid,groups,0);usize n=len(r->path);if(d>=0&&n>=longest){longest=n;result=d;}
    }
    return result;
}
int volume_ring0(const char* path,u32 uid,u32 groups){
    usize v;const char* local;if(fs_dispatch_path(path))return 1;
    return !fat32_path_volume(path,&v,&local)&&!load(v)&&inherited(v,local,uid,groups,2,1);
}
int volume_group_right(const char* path,u32 groups,int write){
    usize v;const char* local;int result=0;usize longest=0;
    if(!groups||fs_dispatch_path(path)||volume_is_metadata(path)||fat32_path_volume(path,&v,&local)||load(v))return 0;
    for(struct Record* r=cache[v].records;r;r=r->next)if(equal(local,r->path)||(r->directory&&(equal(r->path,"/")||prefix(local,r->path)))){
        int d=-1;usize n=len(r->path);
        for(usize i=0;i<r->rule_count;i++){const struct Rule* q=&r->rules[i];int value=q->right[write?1:0];
            if(q->kind==2&&q->id<32&&(groups&(1U<<q->id))&&value>=0&&(d<0||!value))d=value;}
        if(d>=0&&n>=longest){longest=n;result=d;}
    }return result;
}
static int resolve(const char* path,char* out,usize cap,int follow_last,int system){
    char work[PATH_CAP],canonical[PATH_CAP];if(copy(work,path,sizeof(work)))return -1;
    u32 uid=0,groups=0;int identified=!system&&users_identity(&uid,&groups);
    for(usize hop=0;hop<LINK_HOPS;hop++){
        if(fs_dispatch_path(work))return copy(out,work,cap);
        if(identified&&!(groups&1U)){
            if(fat32_canonical_path(work,canonical,sizeof(canonical)))return -1;
        }else{
            if(fat32_canonical_root(work,canonical,sizeof(canonical)))return -1;
        }
        usize v;const char* local;if(fat32_path_volume(canonical,&v,&local))return -1;
        if(volume_is_metadata(canonical))return copy(out,canonical,cap);
        if(load(v))return -1;
        const struct Record* found=link_on(&cache[v],local,follow_last);
        if(!found)return copy(out,canonical,cap);
        usize shortest=found->path_length;
        if(identified){int app=users_app_link?users_app_link(canonical):1;if(app<0||(app&&volume_check(canonical,uid,groups,0)))return -1;}
        char next[PATH_CAP];
        if(found->target[0]=='/'){if(copy(next,found->target,sizeof(next)))return -1;}
        else {
            char root[PATH_CAP];if(root_path(v,root)||join(next,root,found->path))return -1;
            usize n=len(next);while(n&&next[n-1]!='/')n--;next[n]=0;
            if(n+len(found->target)>=sizeof(next))return -1;copy(next+n,found->target,sizeof(next)-n);
        }
        usize n=len(next);if(n+len(local+shortest)>=sizeof(next))return -1;copy(next+n,local+shortest,sizeof(next)-n);
        if(users_normalize_path(next,work,sizeof(work)))return -1;
    }return -1;
}
int volume_resolve(const char* path,char* out,usize cap,int follow_last){return resolve(path,out,cap,follow_last,0);}
int volume_resolve_system(const char* path,char* out,usize cap){return resolve(path,out,cap,1,1);}
static int ensure_metadata(usize v){char root[PATH_CAP],path[PATH_CAP];int legacy;if(metadata_root(v,root,&legacy))return -1;
    const char* dirs[]={"","/perms","/links"};
    for(usize i=0;i<3;i++)if(join(path,root,dirs[i])||raw_mkdir(path))return -1;
    return 0;
}
int volume_init(void){
    if(recovery())return -1;
    if(initialized)return 0;char label[12],path[PATH_CAP];int needs_data=!fat32_get_volume_label(0,label)&&equal(label,"SDOS_SYS"),has_data=0;
    for(usize i=0;i<fat32_get_mount_count();i++){struct FsMountInfo m;fat32_get_mount_info(i,&m);if(equal(m.mount_path,"/data"))has_data=1;}
    char config[4096];if(!raw_read("/SDOS/CONFIG/KERNEL.INI",config,sizeof(config))){const char* p=config;
        while(*p){while(*p==' '||*p=='\t'||*p=='\r'||*p=='\n')p++;const char* first=p;while(*p&&*p!='\n'&&*p!='\r')p++;
            char line[128];usize n=(usize)(p-first);if(n>=sizeof(line))continue;for(usize i=0;i<n;i++)line[i]=first[i];line[n]=0;
            char* eq=line;while(*eq&&*eq!='=')eq++;if(!*eq)continue;*eq++=0;char* end=eq-1;while(end>line&&(end[-1]==' '||end[-1]=='\t'))*--end=0;
            while(*eq==' '||*eq=='\t')eq++;end=eq+len(eq);while(end>eq&&(end[-1]==' '||end[-1]=='\t'))*--end=0;
            if(equal(line,"VIRT_PERMS")){if(equal(eq,"0")||equal(eq,"false"))virtual_permissions=0;else if(!equal(eq,"1")&&!equal(eq,"true"))return -1;}
            /* The medium of the installer: /home is a folder of the system volume. */
            if(equal(line,"NO_DATA")&&equal(eq,"1"))needs_data=0;
        }
    }
    if(needs_data&&!has_data)return -1;
    /* Only SDOS-owned volumes get initialized. Other partitions stay untouched. */
    for(usize i=0;i<fat32_get_mount_count();i++){
        struct FsMountInfo m;fat32_get_mount_info(i,&m);if(i&& !equal(m.mount_path,"/data"))continue;
        char meta[PATH_CAP];int legacy;
        if(ensure_metadata(i)||metadata_root(i,meta,&legacy)||join(path,meta,legacy?"/perms/root.json":"/perms/.json"))return -1;
        u32 errors=fat32_read_errors();users_fs_internal(1);int exists=fat32_is_file(path);users_fs_internal(-1);
        if(errors!=fat32_read_errors())return -1;
        if(!exists&&raw_write(path,"{\"path\":\"/\",\"everyone\":{\"read\":true,\"write\":false}}\n"))return -1;
    }
    initialized=1;return 0;
}
int volume_protect_home(const char* name,u32 uid){
    char home[PATH_CAP]="/home/";
    if(len(name)>31)return -1;copy(home+6,name,sizeof(home)-6);
    return volume_protect_home_path(home,uid);
}
int volume_protect_home_path(const char* home,u32 uid){
    char resolved[PATH_CAP],root[PATH_CAP],path[PATH_CAP],text[2048],id[12];int legacy;
    if(!home||home[0]!='/'||len(home)>=PATH_CAP)return -1;
    if(volume_resolve(home,resolved,sizeof(resolved),1))return -1;
    usize v;const char* local;if(fat32_path_volume(resolved,&v,&local)||ensure_metadata(v)||metadata_root(v,root,&legacy))return -1;
    number(id,uid);
    if(legacy){
        if(join(path,root,"/perms/user-")||len(path)+len(id)+6>=sizeof(path))return -1;
        copy(path+len(path),id,sizeof(path)-len(path));copy(path+len(path),".json",sizeof(path)-len(path));
    }else{
        char base[PATH_CAP];if(join(base,root,"/perms")||join(path,base,local))return -1;
        if(copy(path+len(path),"/.json",sizeof(path)-len(path)))return -1;
    }
    u32 errors=fat32_read_errors();users_fs_internal(1);int exists=fat32_is_file(path);users_fs_internal(-1);
    if(errors!=fat32_read_errors())return -1;
    if(load(v))return -1;
    for(struct Record* r=cache[v].records;r;r=r->next){
        if(exists&&equal(r->source,path)){
            if(!r->directory||!equal(r->path,local))return -1;
            for(usize j=0;j<r->rule_count;j++)if(r->rules[j].kind==1&&r->rules[j].id==uid)return 0;
            return -1;
        }
    }
    if(exists||cache[v].count>=RECORD_MAX)return -1;
    if(!legacy){
        char parent[PATH_CAP],base[PATH_CAP];copy(parent,path,sizeof(parent));
        if(join(base,root,"/perms"))return -1;
        usize needed=0;
        /* Preflight every missing directory before changing the metadata tree. */
        for(usize i=len(base)+1;parent[i];i++)if(parent[i]=='/'){
            parent[i]=0;u32 before=fat32_read_errors();int present=raw_dir(parent);parent[i]='/';
            if(before!=fat32_read_errors())return -1;
            if(!present)needed++;
        }
        if(needed>DIRECTORY_MAX-cache[v].directories)return -1;
        for(usize i=len(base)+1;parent[i];i++)if(parent[i]=='/'){
            parent[i]=0;int rc=raw_mkdir(parent);parent[i]='/';if(rc)return -1;
        }
    }
    copy(text,"{\"path\":\"",sizeof(text));copy(text+len(text),local,sizeof(text)-len(text));
    copy(text+len(text),"\",\"everyone\":{\"read\":false,\"write\":false},\"uid\":{\"",sizeof(text)-len(text));
    copy(text+len(text),id,sizeof(text)-len(text));copy(text+len(text),"\":{\"read\":true,\"write\":true}}}\n",sizeof(text)-len(text));
    return raw_write(path,text);
}
/* ---- changing rules ---- */
static int rule_place(const char* path,usize* v,const char** local,char* resolved){
    char normal[PATH_CAP];if(recovery()||users_normalize_path(path,normal,sizeof(normal))||volume_resolve(normal,resolved,PATH_CAP,1)||
       volume_is_metadata(resolved)||(fs_dispatch_path(resolved)&&!right_device(resolved))||fat32_path_volume(resolved,v,local))return USER_INVALID;
    return load(*v)?USER_IO_ERROR:0;
}
int volume_rule_get(struct UserPermissionRequest* q){
    char resolved[PATH_CAP];usize v;const char* local;int rc=rule_place(q->path,&v,&local,resolved);if(rc)return rc;
    const struct Record* r=rule_find(&cache[v],local);if(!r||q->index>=r->rule_count)return USER_NOT_FOUND;
    const struct Rule* p=&r->rules[q->index];
    q->kind=p->kind;q->id=p->id;q->read=p->right[0];q->write=p->right[1];q->ring0=p->right[2];return 0;
}
struct Text { char* p; usize n; int error; };
static void add(struct Text* t,const char* s){while(*s){if(t->n+1>=JSON_CAP){t->error=1;return;}t->p[t->n++]=*s++;}t->p[t->n]=0;}
static void add_rights(struct Text* t,const struct Rule* q){
    int any=0;add(t,"{");
    for(int i=0;i<3;i++)if(q->right[i]>=0){if(any++)add(t,",");add(t,"\"");add(t,right_names[i]);add(t,q->right[i]?"\":true":"\":false");}
    add(t,"}");
}
int volume_rule_set(const struct UserPermissionRequest* q){
    char resolved[PATH_CAP],root[PATH_CAP],base[PATH_CAP],file[PATH_CAP];usize v;const char* local;
    int rc=rule_place(q->path,&v,&local,resolved);if(rc)return rc;
    if(!normalize_local(local)||q->kind>2||(q->kind==2&&q->id>=16)||(q->kind==1&&q->id==NOBODY))return USER_INVALID;
    struct Rule fresh={.id=q->kind?q->id:0,.kind=(u8)q->kind,.right={(signed char)(q->read<0?-1:q->read!=0),(signed char)(q->write<0?-1:q->write!=0),(signed char)(q->ring0<0?-1:q->ring0!=0)}};
    int says=fresh.right[0]>=0||fresh.right[1]>=0||fresh.right[2]>=0,legacy;
    u32 errors=fat32_read_errors();int directory=raw_dir(resolved);
    users_fs_internal(1);int is_file=fat32_is_file(resolved);users_fs_internal(-1);
    if(errors!=fat32_read_errors())return USER_IO_ERROR;
    if(!directory&&!is_file)return USER_NOT_FOUND;
    if(ensure_metadata(v)||metadata_root(v,root,&legacy))return USER_IO_ERROR;
    struct Record* old=rule_find(&cache[v],local);
    if(old&&old->directory!=directory)return USER_INVALID;      /* a rule left from something else of this name */
    if(old)copy(file,old->source,sizeof(file));
    else if(legacy)return USER_INVALID;
    else {
        if(join(base,root,"/perms")||join(file,base,equal(local,"/")?"":local))return USER_INVALID;
        if(copy(file+len(file),directory?"/.json":".json",sizeof(file)-len(file)))return USER_INVALID;
        if(cache[v].count>=RECORD_MAX||!says)return says?USER_LIMIT:USER_NOT_FOUND;
        usize needed=0;
        for(int make=0;make<2;make++)for(usize i=len(base)+1;file[i];i++)if(file[i]=='/'){
            file[i]=0;int failed=0;
            if(make)failed=raw_mkdir(file);else {errors=fat32_read_errors();if(!raw_dir(file))needed++;failed=errors!=fat32_read_errors();}
            file[i]='/';if(failed)return USER_IO_ERROR;
            if(needed>DIRECTORY_MAX-cache[v].directories)return USER_LIMIT;
        }
        if(load(v))return USER_IO_ERROR;
    }
    old=rule_find(&cache[v],local);
    char* text=kernel_api_mem_alloc(JSON_CAP);if(!text)return USER_LIMIT;
    struct Text t={text,0,0};usize count=0;int found=0;
    add(&t,"{\"path\":\"");add(&t,local);add(&t,"\"");
    static const char* const kinds[3]={",\"everyone\":",",\"uid\":{",",\"gid\":{"};
    for(int kind=0;kind<3;kind++){
        int any=0;
        for(usize i=0;i<=(old?old->rule_count:0);i++){
            const struct Rule* p=old&&i<old->rule_count?&old->rules[i]:0;
            if(p?p->kind!=kind:(int)q->kind!=kind||found)continue;
            if(p&&p->kind==fresh.kind&&p->id==fresh.id)found=1,p=0;
            if(!p&&!says)continue;
            if(!p)p=&fresh;
            count++;
            if(!any++)add(&t,kinds[kind]);else add(&t,",");
            if(kind){char id[12];number(id,p->id);add(&t,"\"");add(&t,id);add(&t,"\":");}
            add_rights(&t,p);
        }
        if(kind&&any)add(&t,"}");
    }
    add(&t,"}\n");
    /* One file that cannot be read back would lock the whole volume. */
    struct Parsed* check=kernel_api_mem_alloc(sizeof(*check));
    int bad=!check||parse(text,check,0,0);if(check)kernel_api_mem_free(check);
    if(count>RULE_MAX||t.error||bad)rc=USER_LIMIT;
    else if(!count&&!equal(local,"/")){
        users_fs_internal(1);rc=fat32_delete_file(file)?USER_IO_ERROR:0;users_fs_internal(-1);volume_note_write(file);
    }else rc=raw_write(file,text)?USER_IO_ERROR:0;
    kernel_api_mem_free(text);return rc;
}
int volume_next_uid(u32 first,u32* out){
    char resolved[PATH_CAP],root[PATH_CAP],path[PATH_CAP],id[12];
    usize v;const char* local;
    if(!out||volume_resolve("/home",resolved,sizeof(resolved),1)||
       fat32_path_volume(resolved,&v,&local)||root_path(v,root)||load(v))return -1;
    int legacy;char meta[PATH_CAP];if(metadata_root(v,meta,&legacy))return -1;
    usize reserved=legacy?RECORD_MAX:0;
    for(struct Record* r=cache[v].records;r;r=r->next)
        for(usize j=0;j<r->rule_count;j++)if(r->rules[j].kind==1)reserved++;
    /* UID references in retained ACLs reserve identities after failed saves or
       account deletion, independent of the policy filename. */
    for(usize attempt=0;attempt<=reserved&&first<0xffffffffU;attempt++,first++){
        int exists=0;
        for(struct Record* r=cache[v].records;r&&!exists;r=r->next)
            for(usize j=0;j<r->rule_count;j++)if(r->rules[j].kind==1&&r->rules[j].id==first){exists=1;break;}
        if(legacy&&!exists){
            number(id,first);if(join(path,meta,"/perms/user-"))return -1;
            if(copy(path+len(path),id,sizeof(path)-len(path))||copy(path+len(path),".json",sizeof(path)-len(path)))return -1;
            u32 errors=fat32_read_errors();users_fs_internal(1);exists=fat32_is_file(path)||fat32_is_dir(path);users_fs_internal(-1);
            if(fat32_read_errors()!=errors)return -1;
        }
        if(!exists){*out=first;return 0;}
    }
    return -1;
}
int volume_readlink(const char* link,char* target,usize capacity){
    if(recovery())return -1;
    if(users_fs_is_internal())return -1;
    char path[PATH_CAP];if(users_fs_prepare_mode(link,path,sizeof(path),0,0))return -1;
    usize v;const char* local;if(fat32_path_volume(path,&v,&local)||load(v))return -1;
    const struct Record* r=link_find(&cache[v],local);
    return r?copy(target,r->target,capacity):-1;
}
int volume_symlink(const char* target,const char* link){
    if(recovery())return -1;
    if(!target||!*target||len(target)>=PATH_CAP)return -1;
    for(const char* p=target;*p;p++)if(*p=='"'||*p=='\\'||(u8)*p<32)return -1;
    char path[PATH_CAP],root[PATH_CAP],file[PATH_CAP],text[PATH_CAP*2+64];
    int access=users_fs_prepare_mode(link,path,sizeof(path),1,0);if(access)return access;
    if(equal(path,"/"))return -1;
    usize v;const char* local;if(fat32_path_volume(path,&v,&local)||load(v)||equal(local,"/")||!normalize_local(local))return -1;
    struct Cache* c=&cache[v];if(link_find(c,local)||c->count>=RECORD_MAX)return -1;
    users_fs_internal(1);int exists=fat32_is_file(path)||fat32_is_dir(path);users_fs_internal(-1);if(exists)return -1;
    char parent[PATH_CAP];copy(parent,path,sizeof(parent));usize n=len(parent);while(n>1&&parent[n-1]!='/')n--;if(n>1)n--;parent[n]=0;if(!raw_dir(parent))return -1;
    int legacy;if(ensure_metadata(v)||metadata_root(v,root,&legacy))return -1;
    u32 serial=c->serial?c->serial:1;const u32 end=serial+2U*RECORD_MAX;for(;serial<end;serial++){char id[12];number(id,serial);join(file,root,"/links/link-");copy(file+len(file),id,sizeof(file)-len(file));copy(file+len(file),".json",sizeof(file)-len(file));
        users_fs_internal(1);exists=fat32_is_file(file);users_fs_internal(-1);if(!exists)break;
    }if(serial==end)return -1;
    copy(text,"{\"path\":\"",sizeof(text));copy(text+len(text),local,sizeof(text)-len(text));copy(text+len(text),"\",\"target\":\"",sizeof(text)-len(text));copy(text+len(text),target,sizeof(text)-len(text));copy(text+len(text),"\"}\n",sizeof(text)-len(text));
    /* The new link joins those in memory; reading all of them again is only for when that fails. */
    struct Parsed* parsed=kernel_api_mem_alloc(sizeof(*parsed));struct Record* r=0;
    if(parsed&&!parse(text,parsed,1,0))r=record_new(parsed,file,1);
    if(parsed)kernel_api_mem_free(parsed);
    int rc=raw_write(file,text);                /* also says that the memory is out of date */
    if(rc||!r){if(r)kernel_api_mem_free(r);return rc;}
    if(link_find(c,r->path)){kernel_api_mem_free(r);return 0;}   /* read anew in the meantime */
    link_add(c,r);c->serial=serial+1U;c->loaded=1;return 0;
}
int volume_delete_link(const char* input){
    if(recovery())return 0;
    if(users_fs_is_internal())return 0;
    char path[PATH_CAP];int access=users_fs_prepare_mode(input,path,sizeof(path),1,0);if(access)return access;
    if(volume_is_metadata(path))return 0;
    usize v;const char* local;if(fat32_path_volume(path,&v,&local)||load(v))return -1;
    struct Record* r=link_find(&cache[v],local);if(!r)return 0;
    users_fs_internal(1);int rc=fat32_delete_file(r->source);users_fs_internal(-1);
    if(rc){cache[v].loaded=0;return rc;}
    link_remove(&cache[v],r);return 1;
}
int volume_refuse_link_mutation(const char* input){
    if(recovery())return 0;
    if(users_fs_is_internal())return 0;
    char path[PATH_CAP];if(users_fs_prepare_mode(input,path,sizeof(path),1,0))return 1;
    if(volume_is_metadata(path))return 0;
    usize v;const char* local;if(fat32_path_volume(path,&v,&local)||load(v))return 1;
    return link_find(&cache[v],local)!=0;
}
int volume_list_extra(const char* path,usize index,struct FsDirEntry* out,usize* physical_index){
    *physical_index=index;if(users_fs_is_internal()||recovery())return 0;
    usize v;const char* local;if(fat32_path_volume(path,&v,&local)||load(v))return -1;
    if(v==0&&equal(local,"/")&&fs_dispatch_path("/mnt")&&!fat32_has_directory_entry("/","mnt")){
        if(!index){copy(out->name,"mnt",sizeof(out->name));out->is_directory=1;out->size=0;return 1;}index--;
    }
    if(v==0&&equal(local,"/")&&fs_dispatch_path("/dev")&&!fat32_has_directory_entry("/","dev")){
        if(!index){copy(out->name,"dev",sizeof(out->name));out->is_directory=1;out->size=0;return 1;}index--;
    }
    if(v==0&&equal(local,"/")&&!fat32_has_directory_entry("/","data")){
        for(usize m=1;m<fat32_get_mount_count();m++){struct FsMountInfo info;fat32_get_mount_info(m,&info);if(!equal(info.mount_path,"/data"))continue;
            if(!index){copy(out->name,"data",sizeof(out->name));out->is_directory=1;out->size=0;return 1;}index--;break;
        }
    }
    usize n=len(local);u32 h=cache[v].link_count?hash_of(local,n):0;
    for(struct Record* r=cache[v].link_count?cache[v].buckets[LINK_BUCKETS+h%LINK_BUCKETS]:0;r;r=r->same_parent){
        if(r->parent_hash!=h||r->parent_length!=n||!same(r->path,local,n)||prefix(r->path,META_DIR)||prefix(r->path,LEGACY_DIR))continue;
        const char* name=r->path+n+(n>1);
        if(!index){copy(out->name,name,sizeof(out->name));char root[PATH_CAP],full[PATH_CAP],target[PATH_CAP];root_path(v,root);join(full,root,r->path);
            out->is_directory=0;out->size=0;
            if(!users_fs_prepare(full,target,sizeof(target),0)){users_fs_internal(1);out->is_directory=(u8)fat32_is_dir(target);if(!out->is_directory){usize size=0;if(!fat32_get_file_size(target,&size))out->size=(u32)size;}users_fs_internal(-1);}return 1;
        }index--;
    }
    *physical_index=index;return 0;
}
