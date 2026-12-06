#include "volume.h"
#include "fat32.h"
#include "users.h"
#include "kernel_api.h"
#include "fs_dispatch.h"

#define PATH_CAP 1024U
#define JSON_CAP 16384U
#define RULE_MAX 64U
#define RECORD_MAX 1024U
#define LINK_HOPS 32U
#define META_DIR "/__sdos_vol__"
#define LEGACY_DIR "/sdos_vol"
#define DIRECTORY_MAX 1024U
struct Rule { u32 id; u8 kind; signed char read,write; };
struct Record {
    struct Record* next;
    char path[PATH_CAP],target[PATH_CAP],source[PATH_CAP];
    struct Rule rules[RULE_MAX];
    usize rule_count;
    int link,directory;
};
struct Cache { struct Record* records; usize directories; int loaded,loading,error; };
static struct Cache cache[FS_MAX_MOUNTS];
void volume_mount_changed(usize index){if(index<FS_MAX_MOUNTS)cache[index].loaded=0;}
static int initialized,virtual_permissions=1;
extern int users_in_recovery(void) __attribute__((weak));
static int recovery(void){return users_in_recovery&&users_in_recovery();}
static usize len(const char* s){usize n=0;while(s[n])n++;return n;}
static char lower(char c){return c>='A'&&c<='Z'?c+32:c;}
static int equal(const char* a,const char* b){while(*a&&lower(*a)==lower(*b)){a++;b++;}return lower(*a)==lower(*b);}
static int prefix(const char* a,const char* b){while(*b)if(lower(*a++)!=lower(*b++))return 0;return !*a||*a=='/';}
static int copy(char* d,const char* s,usize cap){if(!d||!s||!cap)return -1;usize n=len(s);if(n>=cap)return -1;for(usize i=0;i<=n;i++)d[i]=s[i];return 0;}
static int join(char* d,const char* a,const char* b){usize n=len(a);if(n==1&&*a=='/')n=0;if(n+len(b)>=PATH_CAP)return -1;for(usize i=0;i<n;i++)d[i]=a[i];return copy(d+n,b,PATH_CAP-n);}
static void number(char* p,u32 v){char digits[11];int n=0;do{digits[n++]=(char)('0'+v%10);v/=10;}while(v);while(n)*p++=digits[--n];*p=0;}
static void release(struct Record* p){while(p){struct Record* next=p->next;kernel_api_mem_free(p);p=next;}}
static int root_path(usize index,char* path){struct FsMountInfo m;if(!fat32_get_mount_info(index,&m))return -1;return copy(path,m.mount_path,PATH_CAP);}
static int raw_read(const char* path,char* data,usize cap){usize n=0,size=0;users_fs_internal(1);int rc=fat32_get_file_size(path,&size)||size>=cap||fat32_read_file(path,data,cap-1,&n);users_fs_internal(-1);if(rc)return -1;data[n]=0;return 0;}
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
static void rights(struct Json* j,struct Rule* r){int seen=0;r->read=r->write=-1;take(j,'{');while(!peek(j,'}')&&!j->error){
    if(seen)take(j,',');char key[16];string(j,key,sizeof(key));take(j,':');int bit=equal(key,"read")?1:equal(key,"write")?2:0;
    if(!bit||(seen&bit)){j->error=1;break;}seen|=bit;int v=tri(j);if(bit==1)r->read=(signed char)v;else r->write=(signed char)v;
}take(j,'}');}
static void rule(struct Json* j,struct Record* r,u8 kind,u32 id){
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
static int parse(const char* text,struct Record* r,int link,const char* expected){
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
struct ScanDir {struct ScanDir* next;char path[PATH_CAP],local[PATH_CAP];};
static int scan_records(const char* base,int kind,int legacy,char* text,struct Record** head,usize* count,usize* directory_count){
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
            if(++(*count)>RECORD_MAX){failed=1;break;}
            const char* expected=0;int directory=1;
            if(!kind&&!legacy){
                directory=n==5;
                if(directory)copy(local,dir->local,sizeof(local));
                else {suffix[n-4]=0;if(join(local,dir->local,suffix)){failed=1;break;}}
                expected=local;
            }
            struct Record* r=kernel_api_mem_alloc(sizeof(*r));
            if(!r){failed=1;break;}
            if(raw_read(file,text,JSON_CAP)||parse(text,r,kind,expected)){kernel_api_mem_free(r);failed=1;break;}
            for(struct Record* p=*head;p;p=p->next)if(p->link==r->link&&equal(p->path,r->path)){failed=1;break;}
            r->directory=directory;copy(r->source,file,sizeof(r->source));r->next=*head;*head=r;if(failed)break;
        }
        kernel_api_mem_free(dir);
    }
    while(pending){struct ScanDir* next=pending->next;kernel_api_mem_free(pending);pending=next;}
    if(!kind)*directory_count=directories;
    return failed?-1:0;
}
static int load(usize volume){
    if(volume>=FS_MAX_MOUNTS)return -1;struct Cache* c=&cache[volume];if(c->loaded)return c->error?-1:0;if(c->loading)return -1;
    c->loading=1;struct Record* head=0;int failed=0,legacy=0,io_failed=0;usize count=0,directories=0;u32 errors=fat32_read_errors();char root[PATH_CAP],dir[PATH_CAP];
    char* text=kernel_api_mem_alloc(JSON_CAP);if(!text||metadata_root(volume,root,&legacy)){failed=1;goto done;}
    users_fs_internal(1);
    for(int kind=0;kind<2&&!failed;kind++){
        if(join(dir,root,kind?"/links":"/perms")){failed=1;break;}
        if(!fat32_is_dir(dir))continue;
        if(scan_records(dir,kind,legacy,text,&head,&count,&directories))failed=1;
    }
    users_fs_internal(-1);
done:
    /* A transient disk read still denies this access, but must not permanently
       poison the volume after the device recovers. Never use the partial set. */
    io_failed=fat32_read_errors()!=errors;
    if(io_failed)failed=1;
    if(text)kernel_api_mem_free(text);release(c->records);c->records=head;c->directories=directories;c->error=failed;c->loaded=!io_failed;c->loading=0;return failed?-1:0;
}
int volume_virtual_permissions(void){return virtual_permissions;}
int volume_is_metadata(const char* path){usize v;const char* p;return fs_dispatch_metadata(path)||(!fat32_path_volume(path,&v,&p)&&(prefix(p,META_DIR)||prefix(p,LEGACY_DIR)));}
void volume_note_write(const char* path){usize v;const char* p;if(!fat32_path_volume(path,&v,&p)&&(prefix(p,META_DIR)||prefix(p,LEGACY_DIR)))cache[v].loaded=0;}
static int decision(const struct Record* r,u32 uid,u32 groups,int write){
    int everyone=-1,group_value=-1,group_seen=0;
    for(usize i=0;i<r->rule_count;i++){const struct Rule* q=&r->rules[i];int value=write?q->write:q->read;
        if(q->kind==1&&q->id==uid)return value;
        if(q->kind==0)everyone=value;
        if(q->kind==2&&q->id<32&&(groups&(1U<<q->id))){group_seen=1;if(!value)group_value=0;else if(value>0&&group_value<0)group_value=1;}
    }return group_seen?group_value:everyone;
}
int volume_check(const char* path,u32 uid,u32 groups,int write){
    if(volume_is_metadata(path))return -1;
    if(groups&1U)return 0;usize v;const char* local;if(fat32_path_volume(path,&v,&local)||load(v))return -1;
    int result=0;usize longest=0;
    /* The most-specific non-null decision overrides inherited permissions. */
    for(struct Record* r=cache[v].records;r;r=r->next)if(!r->link&&(equal(local,r->path)||(r->directory&&(equal(r->path,"/")||prefix(local,r->path))))){
        int d=decision(r,uid,groups,write);usize n=len(r->path);if(d>=0&&n>=longest){longest=n;result=d;}
    }return result?0:-1;
}
int volume_resolve(const char* path,char* out,usize cap,int follow_last){
    char work[PATH_CAP],canonical[PATH_CAP];if(copy(work,path,sizeof(work)))return -1;
    u32 uid=0,groups=0;int identified=users_identity(&uid,&groups);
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
        struct Record* found=0;usize shortest=PATH_CAP;
        for(struct Record* r=cache[v].records;r;r=r->next)if(r->link&&prefix(local,r->path)&&
            (follow_last||!equal(local,r->path))&&len(r->path)<shortest){found=r;shortest=len(r->path);}
        if(!found)return copy(out,canonical,cap);
        if(identified&&volume_check(canonical,uid,groups,0))return -1;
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
static int ensure_metadata(usize v){char root[PATH_CAP],path[PATH_CAP];int legacy;if(metadata_root(v,root,&legacy))return -1;
    const char* dirs[]={"","/perms","/links"};
    for(usize i=0;i<3;i++)if(join(path,root,dirs[i])||raw_mkdir(path))return -1;
    return 0;
}
int volume_init(void){
    if(recovery())return -1;
    if(initialized)return 0;char label[12],path[PATH_CAP];int needs_data=!fat32_get_volume_label(0,label)&&equal(label,"SDOS_SYS"),has_data=0;
    for(usize i=0;i<fat32_get_mount_count();i++){struct FsMountInfo m;fat32_get_mount_info(i,&m);if(equal(m.mount_path,"/data"))has_data=1;}
    if(needs_data&&!has_data)return -1;
    char config[4096];if(!raw_read("/SDOS/CONFIG/KERNEL.INI",config,sizeof(config))){const char* p=config;
        while(*p){while(*p==' '||*p=='\t'||*p=='\r'||*p=='\n')p++;const char* first=p;while(*p&&*p!='\n'&&*p!='\r')p++;
            char line[128];usize n=(usize)(p-first);if(n>=sizeof(line))continue;for(usize i=0;i<n;i++)line[i]=first[i];line[n]=0;
            char* eq=line;while(*eq&&*eq!='=')eq++;if(!*eq)continue;*eq++=0;char* end=eq-1;while(end>line&&(end[-1]==' '||end[-1]=='\t'))*--end=0;
            while(*eq==' '||*eq=='\t')eq++;end=eq+len(eq);while(end>eq&&(end[-1]==' '||end[-1]=='\t'))*--end=0;
            if(equal(line,"VIRT_PERMS")){if(equal(eq,"0")||equal(eq,"false"))virtual_permissions=0;else if(!equal(eq,"1")&&!equal(eq,"true"))return -1;}
        }
    }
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
    usize count=0;
    for(struct Record* r=cache[v].records;r;r=r->next){
        if(exists&&equal(r->source,path)){
            if(r->link||!r->directory||!equal(r->path,local))return -1;
            for(usize j=0;j<r->rule_count;j++)if(r->rules[j].kind==1&&r->rules[j].id==uid)return 0;
            return -1;
        }
        count++;
    }
    if(exists||count>=RECORD_MAX)return -1;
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
int volume_next_uid(u32 first,u32* out){
    char resolved[PATH_CAP],root[PATH_CAP],path[PATH_CAP],id[12];
    usize v;const char* local;
    if(!out||volume_resolve("/home",resolved,sizeof(resolved),1)||
       fat32_path_volume(resolved,&v,&local)||root_path(v,root)||load(v))return -1;
    int legacy;char meta[PATH_CAP];if(metadata_root(v,meta,&legacy))return -1;
    usize reserved=legacy?RECORD_MAX:0;
    for(struct Record* r=cache[v].records;r;r=r->next)if(!r->link)
        for(usize j=0;j<r->rule_count;j++)if(r->rules[j].kind==1)reserved++;
    /* UID references in retained ACLs reserve identities after failed saves or
       account deletion, independent of the policy filename. */
    for(usize attempt=0;attempt<=reserved&&first<0xffffffffU;attempt++,first++){
        int exists=0;
        for(struct Record* r=cache[v].records;r&&!exists;r=r->next)if(!r->link)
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
    for(struct Record* r=cache[v].records;r;r=r->next)if(r->link&&equal(local,r->path))return copy(target,r->target,capacity);
    return -1;
}
int volume_symlink(const char* target,const char* link){
    if(recovery())return -1;
    if(!target||!*target||len(target)>=PATH_CAP)return -1;
    for(const char* p=target;*p;p++)if(*p=='"'||*p=='\\'||(u8)*p<32)return -1;
    char path[PATH_CAP],root[PATH_CAP],file[PATH_CAP],text[PATH_CAP*2+64];
    int access=users_fs_prepare_mode(link,path,sizeof(path),1,0);if(access)return access;
    if(equal(path,"/"))return -1;
    usize v;const char* local;if(fat32_path_volume(path,&v,&local)||load(v)||equal(local,"/")||!normalize_local(local))return -1;
    usize count=0;
    for(struct Record* r=cache[v].records;r;r=r->next){if(r->link&&equal(r->path,local))return -1;count++;}
    if(count>=RECORD_MAX)return -1;
    users_fs_internal(1);int exists=fat32_is_file(path)||fat32_is_dir(path);users_fs_internal(-1);if(exists)return -1;
    char parent[PATH_CAP];copy(parent,path,sizeof(parent));usize n=len(parent);while(n>1&&parent[n-1]!='/')n--;if(n>1)n--;parent[n]=0;if(!raw_dir(parent))return -1;
    int legacy;if(ensure_metadata(v)||metadata_root(v,root,&legacy))return -1;
    u32 serial=1;for(;serial<=RECORD_MAX;serial++){char id[12];number(id,serial);join(file,root,"/links/link-");copy(file+len(file),id,sizeof(file)-len(file));copy(file+len(file),".json",sizeof(file)-len(file));
        users_fs_internal(1);exists=fat32_is_file(file);users_fs_internal(-1);if(!exists)break;
    }if(serial>RECORD_MAX)return -1;
    copy(text,"{\"path\":\"",sizeof(text));copy(text+len(text),local,sizeof(text)-len(text));copy(text+len(text),"\",\"target\":\"",sizeof(text)-len(text));copy(text+len(text),target,sizeof(text)-len(text));copy(text+len(text),"\"}\n",sizeof(text)-len(text));
    return raw_write(file,text);
}
int volume_delete_link(const char* input){
    if(recovery())return 0;
    if(users_fs_is_internal())return 0;
    char path[PATH_CAP];int access=users_fs_prepare_mode(input,path,sizeof(path),1,0);if(access)return access;
    if(volume_is_metadata(path))return 0;
    usize v;const char* local;if(fat32_path_volume(path,&v,&local)||load(v))return -1;
    for(struct Record* r=cache[v].records;r;r=r->next)if(r->link&&equal(local,r->path)){
        char file[PATH_CAP];copy(file,r->source,sizeof(file));users_fs_internal(1);int rc=fat32_delete_file(file);users_fs_internal(-1);volume_note_write(file);return rc?rc:1;
    }return 0;
}
int volume_refuse_link_mutation(const char* input){
    if(recovery())return 0;
    if(users_fs_is_internal())return 0;
    char path[PATH_CAP];if(users_fs_prepare_mode(input,path,sizeof(path),1,0))return 1;
    if(volume_is_metadata(path))return 0;
    usize v;const char* local;if(fat32_path_volume(path,&v,&local)||load(v))return 1;
    for(struct Record* r=cache[v].records;r;r=r->next)if(r->link&&equal(local,r->path))return 1;
    return 0;
}
int volume_list_extra(const char* path,usize index,struct FsDirEntry* out,usize* physical_index){
    *physical_index=index;if(users_fs_is_internal()||recovery())return 0;
    usize v;const char* local;if(fat32_path_volume(path,&v,&local)||load(v))return -1;
    if(v==0&&equal(local,"/")&&fs_dispatch_path("/mnt")&&!fat32_has_directory_entry("/","mnt")){
        if(!index){copy(out->name,"mnt",sizeof(out->name));out->is_directory=1;out->size=0;return 1;}index--;
    }
    if(v==0&&equal(local,"/")&&!fat32_has_directory_entry("/","data")){
        for(usize m=1;m<fat32_get_mount_count();m++){struct FsMountInfo info;fat32_get_mount_info(m,&info);if(!equal(info.mount_path,"/data"))continue;
            if(!index){copy(out->name,"data",sizeof(out->name));out->is_directory=1;out->size=0;return 1;}index--;break;
        }
    }
    for(struct Record* r=cache[v].records;r;r=r->next)if(r->link){
        if(prefix(r->path,META_DIR)||prefix(r->path,LEGACY_DIR))continue;
        char parent[PATH_CAP];copy(parent,r->path,sizeof(parent));usize n=len(parent);while(n>1&&parent[n-1]!='/')n--;const char* name=r->path+n;if(n>1)n--;parent[n]=0;
        if(!equal(parent,local))continue;
        if(!index){copy(out->name,name,sizeof(out->name));char root[PATH_CAP],full[PATH_CAP],target[PATH_CAP];root_path(v,root);join(full,root,r->path);
            out->is_directory=0;out->size=0;
            if(!users_fs_prepare(full,target,sizeof(target),0)){users_fs_internal(1);out->is_directory=(u8)fat32_is_dir(target);if(!out->is_directory){usize size=0;if(!fat32_get_file_size(target,&size))out->size=(u32)size;}users_fs_internal(-1);}return 1;
        }index--;
    }
    *physical_index=index;return 0;
}
