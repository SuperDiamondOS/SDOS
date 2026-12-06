#include "iso9660.h"

static void iso_zero(void* p,u32 n) { u8* b=p; while(n--) *b++=0; }
static void iso_copy(void* d,const void* s,u32 n) { u8* a=d; const u8* b=s; while(n--) *a++=*b++; }
static u32 iso_le32(const u8* b) { return b[0]|((u32)b[1]<<8)|((u32)b[2]<<16)|((u32)b[3]<<24); }
static u32 iso_be32(const u8* b) { return ((u32)b[0]<<24)|((u32)b[1]<<16)|((u32)b[2]<<8)|b[3]; }
static int iso_733(const u8* p,u32* n) { *n=iso_le32(p); return *n==iso_be32(p+4); }
static int iso_723(const u8* p,u32* n) { *n=p[0]|((u32)p[1]<<8); return *n==(((u32)p[2]<<8)|p[3]); }
static int iso_block(struct Iso9660Volume* v,u32 block) {
    if(!v->read||block>=v->sector_count/4)return 0;
    return v->read(v->context,v->first_sector+block*4,4,v->scratch)!=0;
}
static int iso_record(struct Iso9660Volume* v,const u8* p,u32 remaining,struct Iso9660Node* out) {
    u32 extent,size,sequence,n;
    if(remaining<34||p[0]<34||p[0]>remaining||p[32]==0||33U+p[32]>p[0])return 0;
    if(!iso_733(p+2,&extent)||!iso_733(p+10,&size)||!iso_723(p+28,&sequence)||sequence!=1)return 0;
    /* Multi-extent, interleaved and associated files are deliberately unsupported. */
    if((p[25]&(0x80|4))||p[26]||p[27]||extent>v->blocks||p[1]>v->blocks-extent)return 0;
    extent+=p[1]; n=size/2048+(size%2048!=0);
    if(n>v->blocks-extent)return 0;
    iso_zero(out,sizeof(*out)); out->extent=extent; out->size=size; out->is_directory=(p[25]&2)!=0;
    n=p[32];
    if(n==1&&p[33]<2) {
        out->name[0]='.'; if(p[33])out->name[1]='.';
    } else {
        u32 len=0;
        while(len<n&&p[33+len]!=';')len++;
        if(len&&p[33+len-1]=='.')len--;
        if(!len||len>=sizeof(out->name))return 0;
        for(u32 i=0;i<len;i++) {
            u8 c=p[33+i]; if(c<32||c>126||c=='/'||c=='\\')return 0;
            out->name[i]=(char)c;
        }
    }
    if(out->is_directory&&(!size||size%2048||size>16U*1024U*1024U))return 0;
    return 1;
}
static int iso_mount(struct Iso9660Volume* v,iso9660_read_fn read,void* context,u32 first,u32 sectors) {
    int primary=0,terminated=0;
    if(!v)return 0;
    iso_zero(v,sizeof(*v));
    if(!read||sectors<18*4||sectors-1>0xffffffffU-first)return 0;
    v->read=read; v->context=context; v->first_sector=first; v->sector_count=sectors;
    for(u32 i=16;i<80&&i<sectors/4;i++) {
        if(!iso_block(v,i))goto fail;
        const u8* p=v->scratch;
        if(p[1]!='C'||p[2]!='D'||p[3]!='0'||p[4]!='0'||p[5]!='1'||p[6]!=1)goto fail;
        if(p[0]==255) { terminated=1; break; }
        if(p[0]!=1||primary)continue;
        u32 blocks,size,set_size,sequence;
        if(!iso_733(p+80,&blocks)||!blocks||blocks>sectors/4||
           !iso_723(p+128,&size)||size!=2048||!iso_723(p+120,&set_size)||set_size!=1||
           !iso_723(p+124,&sequence)||sequence!=1)goto fail;
        v->blocks=blocks;
        if(!iso_record(v,p+156,2048-156,&v->root)||!v->root.is_directory)goto fail;
        v->root.name[0]='/'; v->root.name[1]=0;
        u32 n=32; while(n&&p[40+n-1]==' ')n--;
        for(u32 j=0;j<n;j++)v->label[j]=(p[40+j]>=32&&p[40+j]<127)?(char)p[40+j]:'_';
        primary=1;
    }
    if(!primary||!terminated)goto fail;
    v->abi=ISO9660_ABI; return 1;
fail:
    iso_zero(v,sizeof(*v)); return 0;
}
/* Zero-length records pad to the end of one logical block, never the volume. */
static int iso_next(struct Iso9660Volume* v,const struct Iso9660Node* dir,u32* pos,struct Iso9660Node* node) {
    while(*pos<dir->size) {
        u32 offset=*pos%2048,remaining=2048-offset;
        if(!iso_block(v,dir->extent+*pos/2048))return -1;
        const u8* p=v->scratch+offset; u32 length=p[0];
        if(!length) { *pos+=remaining; continue; }
        if(length>remaining||length>dir->size-*pos||!iso_record(v,p,remaining,node))return -1;
        *pos+=length; return 1;
    }
    return 0;
}
static int iso_equal(const char* a,const char* b,u32 length) {
    for(u32 i=0;i<length;i++) {
        u8 x=(u8)a[i],y=(u8)b[i];
        if(!x)return 0;
        if(x>='a'&&x<='z')x-=32;
        if(y>='a'&&y<='z')y-=32;
        if(x!=y)return 0;
    }
    return a[length]==0;
}
static int iso_stat(struct Iso9660Volume* v,const char* path,struct Iso9660Node* out) {
    const char* parts[32]; u32 lengths[32],depth=0,seen=0;
    if(!v||v->abi!=ISO9660_ABI||!path||!out)return 0;
    while(*path) {
        if(++seen>4096)return 0;
        if(*path=='/') { path++; continue; }
        const char* start=path; u32 n=0;
        while(*path&&*path!='/') { path++; if(++n>=ISO9660_NAME_MAX||++seen>4096)return 0; }
        if(n==1&&start[0]=='.')continue;
        if(n==2&&start[0]=='.'&&start[1]=='.') { if(depth)depth--; continue; }
        if(depth==32)return 0;
        parts[depth]=start; lengths[depth++]=n;
    }
    struct Iso9660Node current=v->root;
    for(u32 i=0;i<depth;i++) {
        u32 pos=0; int found=0,status;
        struct Iso9660Node entry;
        if(!current.is_directory)return 0;
        while((status=iso_next(v,&current,&pos,&entry))>0) {
            if(iso_equal(entry.name,parts[i],lengths[i])) { current=entry; found=1; break; }
        }
        if(!found)return 0;
    }
    *out=current; return 1;
}
static int iso_list(struct Iso9660Volume* v,const char* path,iso9660_list_fn callback,void* context) {
    struct Iso9660Node dir,entry; u32 pos=0; int status;
    if(!callback||!iso_stat(v,path,&dir)||!dir.is_directory)return 0;
    while((status=iso_next(v,&dir,&pos,&entry))>0) {
        if(entry.name[0]=='.'&&(!entry.name[1]||(entry.name[1]=='.'&&!entry.name[2])))continue;
        if(!callback(context,&entry))return 1;
    }
    return status==0;
}
static int iso_read_area(struct Iso9660Volume* v,const char* path,u32 offset,void* out,u32 capacity,u32* read) {
    struct Iso9660Node file;
    if(read)*read=0;
    if(!read||(!out&&capacity)||!iso_stat(v,path,&file)||file.is_directory||offset>file.size)return 0;
    u32 n=file.size-offset; if(n>capacity)n=capacity;
    u8* p=out; u32 remaining=n;
    while(remaining) {
        u32 part=2048-offset%2048; if(part>remaining)part=remaining;
        if(!iso_block(v,file.extent+offset/2048))return 0;
        iso_copy(p,v->scratch+offset%2048,part); offset+=part; p+=part; remaining-=part; *read+=part;
    }
    return 1;
}
const struct Iso9660Driver* iso9660_driver(void) {
    static const struct Iso9660Driver driver={ISO9660_ABI,sizeof(struct Iso9660Volume),"ISO9660",iso_mount,iso_stat,iso_list,iso_read_area};
    return &driver;
}
