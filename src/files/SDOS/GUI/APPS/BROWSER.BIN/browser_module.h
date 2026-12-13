#ifndef SDOS_BROWSER_MODULE_H
#define SDOS_BROWSER_MODULE_H
#include "user_api.h"

/* The kernel's library cache shares BSS for repeated opens by one process.
   Tabs need independent QuickJS roots, workers, canvases and job queues.
   Load only the installed runtime, using the same static ELF relocation model
   as the kernel. Never accept a page-supplied module path or exported name. */
#define BROWSER_MODULE_LIMIT (4U*1024U*1024U)
typedef unsigned long long BrowserElfWord;
struct BrowserModule {void* allocation;u8* base;usize size;};
struct BrowserElfSection {
    u32 type,link,info;BrowserElfWord flags,address,offset,size,alignment,entry;
};
static BrowserElfWord bm_read(const u8* p,unsigned n) {
    BrowserElfWord value=0;for(unsigned i=0;i<n;i++)value|=(BrowserElfWord)p[i]<<(i*8);return value;
}
static void bm_write(u8* p,BrowserElfWord value,unsigned n) {
    for(unsigned i=0;i<n;i++)p[i]=(u8)(value>>(i*8));
}
static int bm_fits(BrowserElfWord at,BrowserElfWord n,BrowserElfWord capacity) {
    return at<=capacity&&n<=capacity-at;
}
static struct BrowserElfSection bm_section(const u8* p,int wide) {
    struct BrowserElfSection s={0};s.type=(u32)bm_read(p+4,4);
    if(wide){s.flags=bm_read(p+8,8);s.address=bm_read(p+16,8);s.offset=bm_read(p+24,8);
        s.size=bm_read(p+32,8);s.link=(u32)bm_read(p+40,4);s.info=(u32)bm_read(p+44,4);
        s.alignment=bm_read(p+48,8);s.entry=bm_read(p+56,8);}
    else {s.flags=bm_read(p+8,4);s.address=bm_read(p+12,4);s.offset=bm_read(p+16,4);
        s.size=bm_read(p+20,4);s.link=(u32)bm_read(p+24,4);s.info=(u32)bm_read(p+28,4);
        s.alignment=bm_read(p+32,4);s.entry=bm_read(p+36,4);}
    return s;
}
static void browser_module_close(const struct KernelApi* api,struct BrowserModule* m) {
    if(m->allocation)api->mem_free(m->allocation);*m=(struct BrowserModule){0};
}
#ifndef SDOS_BROWSER_SVC
#define BROWSER_MODULE_ERROR "JavaScript: private QUICKJS.LIB unavailable/invalid"
static int browser_module_load(const struct KernelApi* api,const u8* file,usize length,struct BrowserModule* m) {
    *m=(struct BrowserModule){0};
#ifdef SDOS_X86_64
    const int wide=1;const unsigned machine=62;
#elif defined(SDOS_ARM32)
    const int wide=0;const unsigned machine=40;
#else
    const int wide=0;const unsigned machine=3;
#endif
    unsigned header=wide?64:52,stride=wide?64:40;
    if(!file||length<header||length>BROWSER_MODULE_LIMIT||bm_read(file,4)!=0x464c457fU||
       file[4]!=(wide?2:1)||file[5]!=1||file[6]!=1||bm_read(file+18,2)!=machine||
       bm_read(file+16,2)!=2||bm_read(file+20,4)!=1)return -1;
    BrowserElfWord offset=bm_read(file+(wide?40:32),wide?8:4);
    unsigned count=(unsigned)bm_read(file+(wide?60:48),2);
    if(bm_read(file+(wide?58:46),2)!=stride||!count||count>1024||!bm_fits(offset,(usize)count*stride,length))return -1;
    usize size=0,alignment=4096;
    for(unsigned i=0;i<count;i++) {
        struct BrowserElfSection s=bm_section(file+(usize)offset+i*stride,wide);
        if(!(s.flags&2))continue;
        if((s.flags&1024)||!bm_fits(s.address,s.size,BROWSER_MODULE_LIMIT)||s.alignment>65536||
           (s.alignment&&((s.alignment&(s.alignment-1))||(s.address&(s.alignment-1))))||
           (s.type!=8&&!bm_fits(s.offset,s.size,length)))return -1;
        if(s.address+s.size>size)size=(usize)(s.address+s.size);
        if(s.alignment>alignment)alignment=(usize)s.alignment;
        for(unsigned j=0;j<i;j++) {
            struct BrowserElfSection t=bm_section(file+(usize)offset+j*stride,wide);
            if((t.flags&2)&&s.size&&t.size&&s.address<t.address+t.size&&t.address<s.address+s.size)return -1;
        }
    }
    if(size<40)return -1;
    m->allocation=api->mem_alloc(size+alignment-1);if(!m->allocation)return -1;
    m->base=(u8*)(((usize)m->allocation+alignment-1)&~(alignment-1));m->size=size;
    for(usize i=0;i<size;i++)m->base[i]=0;
    for(unsigned i=0;i<count;i++) {
        struct BrowserElfSection s=bm_section(file+(usize)offset+i*stride,wide);
        if((s.flags&2)&&s.type!=8)for(usize j=0;j<(usize)s.size;j++)m->base[(usize)s.address+j]=file[(usize)s.offset+j];
    }
#ifdef SDOS_ARM32
    unsigned names_index=(unsigned)bm_read(file+50,2);if(names_index>=count)goto invalid;
    struct BrowserElfSection names=bm_section(file+(usize)offset+names_index*stride,0);
    if(!bm_fits(names.offset,names.size,length))goto invalid;
    for(unsigned i=0;i<count;i++) {
        const u8* section=file+(usize)offset+i*stride;struct BrowserElfSection s=bm_section(section,0);
        usize name=(usize)bm_read(section,4);if(!(s.flags&2)||!bm_fits(name,5,names.size))continue;
        const u8* n=file+(usize)names.offset+name;
        if(n[0]!='.'||n[1]!='g'||n[2]!='o'||n[3]!='t'||n[4])continue;
        if(s.size%4)goto invalid;
        for(usize j=0;j<(usize)s.size;j+=4){u8* p=m->base+(usize)s.address+j;u32 v=(u32)bm_read(p,4);
            if(v>=size)goto invalid;bm_write(p,v+(usize)m->base,4);}
    }
#endif
    for(unsigned i=0;i<count;i++) {
        struct BrowserElfSection r=bm_section(file+(usize)offset+i*stride,wide);
        if(r.type!=4&&r.type!=9)continue;
        if(r.info>=count||r.link>=count)goto invalid;
        struct BrowserElfSection target=bm_section(file+(usize)offset+r.info*stride,wide);
        if(!(target.flags&2))continue;
        struct BrowserElfSection syms=bm_section(file+(usize)offset+r.link*stride,wide);
        unsigned entry=wide?24:8,symbol_size=wide?24:16;
        if(r.type!=(wide?4:9)||r.entry!=entry||r.size%entry||!bm_fits(r.offset,r.size,length)||
           syms.type!=2||syms.entry!=symbol_size||syms.size%symbol_size||!bm_fits(syms.offset,syms.size,length))goto invalid;
        for(usize j=0;j<(usize)r.size;j+=entry) {
            const u8* e=file+(usize)r.offset+j;
            BrowserElfWord at=bm_read(e,wide?8:4),info=bm_read(e+(wide?8:4),wide?8:4);
            unsigned type=wide?(unsigned)info:(unsigned)info&255U;
            BrowserElfWord index=wide?info>>32:info>>8;
            if(!type)continue;
            unsigned width=wide&&type==1?8:4;
            if(index>=syms.size/symbol_size||at<target.address||!bm_fits(at-target.address,width,target.size)||!bm_fits(at,width,size))goto invalid;
            const u8* symbol=file+(usize)syms.offset+(usize)index*symbol_size;
            unsigned section=(unsigned)bm_read(symbol+(wide?6:14),2);
            u8* p=m->base+(usize)at;BrowserElfWord value=bm_read(p,width),base=(usize)m->base;
#ifdef SDOS_ARM32
            if(type==40)continue;
#endif
            if(!section||(section>=count&&section!=0xfff1))goto invalid;
            if(section!=0xfff1){
                struct BrowserElfSection owner=bm_section(file+(usize)offset+section*stride,wide);
                BrowserElfWord symbol_value=bm_read(symbol+(wide?8:4),wide?8:4);
                if(!(owner.flags&2)||symbol_value<owner.address||symbol_value-owner.address>owner.size)goto invalid;
            }
            if(wide) {
                if(type==1){if(section!=0xfff1)bm_write(p,value+base,8);}
                else if(type==10||type==11){if(section!=0xfff1){value+=base;if(value>(type==11?0x7fffffffULL:0xffffffffULL))goto invalid;bm_write(p,value,4);}}
                else if(type==2||type==4){if(section==0xfff1){long long v=(int)(u32)value-(long long)base;if(v<-2147483648LL||v>2147483647LL)goto invalid;bm_write(p,(u32)v,4);}}
                else goto invalid;
            } else {
#ifdef SDOS_ARM32
                if(type==2){if(section!=0xfff1)bm_write(p,value+base,4);}
                else if(type==3){if(section==0xfff1)bm_write(p,value-base,4);}
                else if(type==28||type==29||type==42||type==96){if(section==0xfff1)goto invalid;}
                else goto invalid;
#else
                if(type==1){if(section!=0xfff1)bm_write(p,value+base,4);}
                else if(type==2){if(section==0xfff1)bm_write(p,value-base,4);}
                else goto invalid;
#endif
            }
        }
    }
    if(bm_read(m->base,4)!=0x42494c4bU||bm_read(m->base+4,2)!=2)goto invalid;
    unsigned exports=(unsigned)bm_read(m->base+6,2);usize table=8U+exports*32U;
    if(!exports||table>size)goto invalid;
    for(unsigned i=0;i<exports;i++) {
        const u8* e=m->base+8+i*32;usize at=(usize)bm_read(e+4,4);unsigned n=0;int executable=0;
        while(n<24&&e[8+n])n++;
        if(!n||n==24||at<table||at>=size)goto invalid;
        for(unsigned j=0;j<count;j++){struct BrowserElfSection s=bm_section(file+(usize)offset+j*stride,wide);
            if((s.flags&6)==6&&at>=s.address&&at-s.address<s.size)executable=1;}
        if(!executable)goto invalid;
    }
    /* Same executable-heap/cache contract as the kernel's module loader;
       no external symbol resolution or page-selected native modules. */
    return 0;
invalid:
    browser_module_close(api,m);return -1;
}
#endif
static void* browser_module_export(const struct BrowserModule* m,const char* name) {
    if(!m->base)return 0;
    unsigned count=(unsigned)bm_read(m->base+6,2);
    for(unsigned i=0;i<count;i++){const u8* e=m->base+8+i*32;unsigned n=0;
        while(n<24&&name[n]&&name[n]==e[8+n])n++;
        if(n<24&&!name[n]&&!e[8+n])return m->base+(usize)bm_read(e+4,4);}
    return 0;
}
#ifdef SDOS_BROWSER_SVC
/* i686: the relocating loader lives in BROWSVC.LIB (browser_svc.h). */
#define BROWSER_MODULE_ERROR (g_svc?"JavaScript: private QUICKJS.LIB unavailable/invalid":g_svc_error)
static int browser_module_open(const struct KernelApi* api,struct BrowserModule* m) {
    *m=(struct BrowserModule){0};
    return g_svc?g_svc->module_open(api,m):-1;
}
#else
static int browser_module_open(const struct KernelApi* api,struct BrowserModule* m) {
    *m=(struct BrowserModule){0};
    const char* path="/SDOS/LIBS/LANG/QUICKJS.LIB";usize size=0,got=0;
    if(!api->fs_get_file_size||!api->fs_read_file||api->fs_get_file_size(path,&size)||size<52||size>BROWSER_MODULE_LIMIT)return -1;
    u8* file=api->mem_alloc(size);if(!file)return -1;
    int rc=api->fs_read_file(path,file,size,&got)||got!=size?-1:browser_module_load(api,file,size,m);
    api->mem_free(file);return rc;
}
#endif
#endif
