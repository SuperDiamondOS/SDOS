#include "platform64.h"
#include "fat32.h"
#include "kernel_api.h"
#include "terminal.h"
#include "../../core/ring3/ring3.h"
#include <elf.h>
#include <string.h>
/* No app size slot: apps and libraries get heap allocations sized to the
   file and its sections, so in practice free memory is the limit. LIMIT only
   keeps the section arithmetic overflow-free (and 32-bit relocations can
   only reach +-2 GiB anyway). */
#define LIMIT (2047UL*1024*1024)
static int fits(u64 at,u64 n,u64 size){return at<=size && n<=size-at;}
static int exports_valid(const struct Image64* image) {
    if(image->size<40 || memcmp(image->base,"KLIB",4) || *(u16*)(image->base+4)!=2)return 0;
    unsigned count=*(u16*)(image->base+6);u64 table=8UL+count*32UL;
    if(!count || table>image->size)return 0;
    for(unsigned i=0;i<count;i++) {
        const u8* e=image->base+8+i*32;u32 offset=*(const u32*)(e+4);unsigned n=0;
        while(n<24 && e[8+n])n++;
        if(!n || n==24 || offset<table || offset>=image->size)return 0;
    }
    return 1;
}
/* Relocatable objects (ET_REL) are apps compiled on SDOS itself: TCC -r or
   NASM -f elf64 output. Sections are laid out in file order, COMMON symbols
   after them, then a small GOT for GOTPCREL relocations. The entry point is
   the global _start symbol. They always run at ring 3. */
static const char* rel_name(const u8* file,usize length,const Elf64_Shdr* strings,u32 offset) {
    if(!strings || offset>=strings->sh_size || !fits(strings->sh_offset,strings->sh_size,length) ||
       file[strings->sh_offset+strings->sh_size-1])return "?";
    return (const char*)file+strings->sh_offset+offset;
}
static int load_rel64(const u8* file,usize length,struct Image64* out) {
    const Elf64_Ehdr* h=(const Elf64_Ehdr*)file;
    const Elf64_Shdr* sections=(const Elf64_Shdr*)(file+h->e_shoff);
    const Elf64_Shdr* symtab=0;
    for(unsigned i=0;i<h->e_shnum;i++)if(sections[i].sh_type==SHT_SYMTAB){symtab=&sections[i];break;}
    if(!symtab || symtab->sh_entsize!=sizeof(Elf64_Sym) || !fits(symtab->sh_offset,symtab->sh_size,length) ||
       symtab->sh_link>=h->e_shnum)return -3;
    const Elf64_Sym* symbols=(const Elf64_Sym*)(file+symtab->sh_offset);
    usize symbol_count=symtab->sh_size/sizeof(Elf64_Sym);
    const Elf64_Shdr* names=&sections[symtab->sh_link];
    u64* place=alloc64((h->e_shnum+symbol_count)*sizeof(u64));
    if(!place)return -2;
    u64* common=place+h->e_shnum;
    usize size=0,alignment=16,got_slots=0;
    for(unsigned i=0;i<h->e_shnum;i++) {
        const Elf64_Shdr* s=&sections[i];place[i]=0;
        if(!(s->sh_flags&SHF_ALLOC) || !s->sh_size)continue;
        usize a=s->sh_addralign?s->sh_addralign:1;
        /* The size of a NOBITS section is not limited by the file: without this check the sum wraps
           around, and the image is smaller than what is copied and relocated in it. */
        if((a&(a-1)) || a>65536 || s->sh_size>LIMIT || (s->sh_flags&SHF_TLS) || (s->sh_type!=SHT_NOBITS && !fits(s->sh_offset,s->sh_size,length)))goto invalid;
        size=(size+a-1)&~(a-1);place[i]=size;size+=s->sh_size;if(a>alignment)alignment=a;
        if(size>LIMIT)goto invalid;
    }
    for(usize i=0;i<symbol_count;i++) {
        common[i]=0;
        if(symbols[i].st_shndx!=SHN_COMMON)continue;
        usize a=symbols[i].st_value?symbols[i].st_value:8;if(a&(a-1) || a>4096)goto invalid;
        size=(size+a-1)&~(a-1);common[i]=size;
        if(size>LIMIT || symbols[i].st_size>LIMIT)goto invalid;
        size+=symbols[i].st_size;
    }
    for(unsigned i=0;i<h->e_shnum;i++) {
        const Elf64_Shdr* r=&sections[i];
        if(r->sh_type!=SHT_RELA || r->sh_info>=h->e_shnum || !(sections[r->sh_info].sh_flags&SHF_ALLOC))continue;
        if(r->sh_entsize!=sizeof(Elf64_Rela) || !fits(r->sh_offset,r->sh_size,length))goto invalid;
        const Elf64_Rela* e=(const Elf64_Rela*)(file+r->sh_offset);
        for(usize j=0;j<r->sh_size/sizeof(*e);j++){unsigned t=ELF64_R_TYPE(e[j].r_info);if(t==R_X86_64_GOTPCREL||t==R_X86_64_GOTPCRELX||t==R_X86_64_REX_GOTPCRELX)got_slots++;}
    }
    size=(size+7)&~7UL;usize got=size;size+=got_slots*8;
    if(!size || size>LIMIT)goto invalid;
    out->allocation=kernel_api_image_alloc(size+alignment-1);if(!out->allocation)goto invalid;
    out->base=(u8*)(((usize)out->allocation+alignment-1)&~(alignment-1));out->size=size;
    memset(out->base,0,size);
    for(unsigned i=0;i<h->e_shnum;i++) {
        const Elf64_Shdr* s=&sections[i];
        if((s->sh_flags&SHF_ALLOC) && s->sh_type!=SHT_NOBITS && s->sh_size)memcpy(out->base+place[i],file+s->sh_offset,s->sh_size);
    }
    usize used_slots=0;
    for(unsigned i=0;i<h->e_shnum;i++) {
        const Elf64_Shdr* r=&sections[i];
        if(r->sh_type!=SHT_RELA || r->sh_info>=h->e_shnum)continue;
        const Elf64_Shdr* target=&sections[r->sh_info];
        if(!(target->sh_flags&SHF_ALLOC))continue;
        if(r->sh_link!=(unsigned)(symtab-sections))goto invalid_loaded;
        const Elf64_Rela* e=(const Elf64_Rela*)(file+r->sh_offset);
        for(usize j=0;j<r->sh_size/sizeof(*e);j++) {
            unsigned type=ELF64_R_TYPE(e[j].r_info);usize index=ELF64_R_SYM(e[j].r_info);
            if(type==R_X86_64_NONE)continue;
            if(index>=symbol_count || !fits(e[j].r_offset,type==R_X86_64_64||type==R_X86_64_PC64?8:4,target->sh_size))goto invalid_loaded;
            const Elf64_Sym* sym=&symbols[index];u64 S;
            if(sym->st_shndx==SHN_UNDEF) {
                if(ELF64_ST_BIND(sym->st_info)!=STB_WEAK && index) {
                    terminal_print("SDOS: undefined symbol ");terminal_print(rel_name(file,length,names,sym->st_name));terminal_print("\n");
                    goto invalid_loaded;
                }
                S=0;
            } else if(sym->st_shndx==SHN_ABS)S=sym->st_value;
            else if(sym->st_shndx==SHN_COMMON)S=(usize)out->base+common[index];
            else if(sym->st_shndx<h->e_shnum)S=(usize)out->base+place[sym->st_shndx]+sym->st_value;
            else goto invalid_loaded;
            u8* at=out->base+place[r->sh_info]+e[j].r_offset;u64 P=(usize)at;long A=e[j].r_addend;
            if(type==R_X86_64_64)*(u64*)at=S+A;
            else if(type==R_X86_64_PC64)*(u64*)at=S+A-P;
            else if(type==R_X86_64_PC32 || type==R_X86_64_PLT32) {
                long v=(long)(S+A-P);if(v<-2147483648L || v>2147483647L)goto invalid_loaded;*(u32*)at=(u32)v;
            } else if(type==R_X86_64_32 || type==R_X86_64_32S) {
                u64 v=S+A;if(type==R_X86_64_32?v>0xffffffffUL:((long)v<-2147483648L || (long)v>2147483647L))goto invalid_loaded;*(u32*)at=(u32)v;
            } else if(type==R_X86_64_GOTPCREL || type==R_X86_64_GOTPCRELX || type==R_X86_64_REX_GOTPCRELX) {
                u64* slot=(u64*)(out->base+got+used_slots++*8);*slot=S;
                long v=(long)((usize)slot+A-P);if(v<-2147483648L || v>2147483647L)goto invalid_loaded;*(u32*)at=(u32)v;
            } else {
                terminal_print("SDOS: unsupported relocation in object app\n");goto invalid_loaded;
            }
        }
    }
    for(usize i=1;i<symbol_count;i++) {
        const Elf64_Sym* sym=&symbols[i];const char* n=rel_name(file,length,names,sym->st_name);
        if(ELF64_ST_BIND(sym->st_info)==STB_GLOBAL && sym->st_shndx && sym->st_shndx<h->e_shnum &&
           n[0]=='_' && n[1]=='s' && n[2]=='t' && n[3]=='a' && n[4]=='r' && n[5]=='t' && !n[6]) {
            if(!fits(place[sym->st_shndx],1,size) || !fits(sym->st_value,1,size-place[sym->st_shndx]))goto invalid_loaded;
            out->entry=out->base+place[sym->st_shndx]+sym->st_value;break;
        }
    }
    if(!out->entry){terminal_print("SDOS: object app has no _start\n");goto invalid_loaded;}
    out->flags=0x53440001U; /* SDOS_ELF_RING_MAGIC | SDOS_ELF_RING3 */
    free64(place);return 0;
invalid_loaded:
    free64(out->allocation);memset(out,0,sizeof(*out));
invalid:
    free64(place);return -3;
}
int image_from_memory64(const void* data,usize length,struct Image64* out,int library) {
    memset(out,0,sizeof(*out));
    if(!data || length<sizeof(Elf64_Ehdr) || length>LIMIT)return -1;
    const u8* file=data;
    const Elf64_Ehdr* h=(const Elf64_Ehdr*)file;
    if(!library && !memcmp(h->e_ident,ELFMAG,4) && h->e_ident[EI_CLASS]==ELFCLASS64 && h->e_machine==EM_X86_64 &&
       h->e_type==ET_REL && h->e_shentsize==sizeof(Elf64_Shdr) && h->e_shnum && h->e_shnum<=1024 &&
       fits(h->e_shoff,(u64)h->e_shnum*sizeof(Elf64_Shdr),length))
        return load_rel64(file,length,out);
    if(memcmp(h->e_ident,ELFMAG,4) || h->e_ident[EI_CLASS]!=ELFCLASS64 || h->e_ident[EI_DATA]!=ELFDATA2LSB ||
       h->e_machine!=EM_X86_64 || h->e_type!=ET_EXEC || h->e_shentsize!=sizeof(Elf64_Shdr) ||
       !h->e_shnum || h->e_shnum>1024 || !fits(h->e_shoff,(u64)h->e_shnum*sizeof(Elf64_Shdr),length))goto invalid;
    const Elf64_Shdr* sections=(const Elf64_Shdr*)(file+h->e_shoff);usize size=0,alignment=4096;
    for(unsigned i=0;i<h->e_shnum;i++) {
        const Elf64_Shdr* s=&sections[i];if(!(s->sh_flags&SHF_ALLOC))continue;
        if((s->sh_flags&SHF_TLS) || !fits(s->sh_addr,s->sh_size,LIMIT) || s->sh_addralign>65536 ||
            (s->sh_addralign && (s->sh_addralign&(s->sh_addralign-1))) ||
            (s->sh_type!=SHT_NOBITS && !fits(s->sh_offset,s->sh_size,length)))goto invalid;
        if(s->sh_addr+s->sh_size>size)size=s->sh_addr+s->sh_size;
        if(s->sh_addralign>alignment)alignment=s->sh_addralign;
    }
    if(!size || h->e_entry>=size)goto invalid;
    /* Code that runs in ring 0 lies where ring 3 code cannot write: library 2, and programs of ring 0. */
    int kernel=library==2 || (!library && (h->e_flags&(SDOS_ELF_RING_MASK|SDOS_ELF_RING3))!=(SDOS_ELF_RING_MAGIC|SDOS_ELF_RING3));
    out->allocation=kernel?kernel_api_table_alloc(size+alignment-1):kernel_api_image_alloc(size+alignment-1);if(!out->allocation)goto invalid;
    out->base=(u8*)(((usize)out->allocation+alignment-1)&~(alignment-1));out->size=size;
    memset(out->base,0,size);
    for(unsigned i=0;i<h->e_shnum;i++) {
        const Elf64_Shdr* s=&sections[i];
        if((s->sh_flags&SHF_ALLOC) && s->sh_type!=SHT_NOBITS)memcpy(out->base+s->sh_addr,file+s->sh_offset,s->sh_size);
    }
    for(unsigned i=0;i<h->e_shnum;i++) {
        const Elf64_Shdr* r=&sections[i];
        if(r->sh_type!=SHT_RELA)continue;
        if(r->sh_info>=h->e_shnum || r->sh_link>=h->e_shnum)goto invalid;
        const Elf64_Shdr* target=&sections[r->sh_info];if(!(target->sh_flags&SHF_ALLOC))continue;
        const Elf64_Shdr* syms=&sections[r->sh_link];
        if(r->sh_entsize!=sizeof(Elf64_Rela) || r->sh_size%sizeof(Elf64_Rela) || !fits(r->sh_offset,r->sh_size,length) ||
           syms->sh_entsize!=sizeof(Elf64_Sym) || !fits(syms->sh_offset,syms->sh_size,length))goto invalid;
        const Elf64_Rela* entries=(const Elf64_Rela*)(file+r->sh_offset);
        const Elf64_Sym* symbols=(const Elf64_Sym*)(file+syms->sh_offset);
        for(usize j=0;j<r->sh_size/sizeof(*entries);j++) {
            unsigned type=ELF64_R_TYPE(entries[j].r_info);u64 index=ELF64_R_SYM(entries[j].r_info),at=entries[j].r_offset;
            if(type==R_X86_64_NONE)continue;
            unsigned width=type==R_X86_64_64?8:4;
            if(index>=syms->sh_size/sizeof(*symbols) || !fits(at,width,size) || at<target->sh_addr || !fits(at-target->sh_addr,width,target->sh_size))goto invalid;
            unsigned section=symbols[index].st_shndx;
            if(section==SHN_UNDEF || (section>=h->e_shnum && section!=SHN_ABS))goto invalid;
            if(type==R_X86_64_64) {if(section!=SHN_ABS)*(u64*)(out->base+at)+=(usize)out->base;}
            else if(type==R_X86_64_32 || type==R_X86_64_32S) {
                if(section!=SHN_ABS) {
                    u64 value=*(u32*)(out->base+at)+(usize)out->base;
                    if(value>(type==R_X86_64_32S?0x7fffffffUL:0xffffffffUL))goto invalid;
                    *(u32*)(out->base+at)=(u32)value;
                }
            } else if(type==R_X86_64_PC32 || type==R_X86_64_PLT32) {
                if(section==SHN_ABS) {
                    long value=(int)*(u32*)(out->base+at)-(long)(usize)out->base;
                    if(value<-2147483648L || value>2147483647L)goto invalid;
                    *(u32*)(out->base+at)=(u32)value;
                }
            } else goto invalid;
        }
    }
    out->entry=out->base+h->e_entry;
    out->flags=h->e_flags;
    if(library && !exports_valid(out))goto invalid;
    return 0;
invalid:
    free64(out->allocation);memset(out,0,sizeof(*out));return -3;
}
int image_load64(const char* path,struct Image64* out,int library) {
    memset(out,0,sizeof(*out));usize length=0,got=0;
    if(fat32_get_file_size(path,&length) || length<sizeof(Elf64_Ehdr) || length>LIMIT)return -1;
    u8* file=alloc64(length);if(!file)return -2;
    int rc=-3;
    /* A disk that fails one read must not stop startup or lose an app: try
       again, and say so. */
    u64 before=0;
    for(int attempt=0;attempt<3;attempt++) {
        got=0;
        if(fat32_read_file(path,file,length,&got) || got!=length) {
            terminal_print("Disk read error: ");terminal_print(path);terminal_print("\n");
            rc=-3;before=0;continue;
        }
        rc=image_from_memory64(file,length,out,library);
        if(rc!=-3)break;
        /* Not a valid program: only a second read with other data is a disk fault. */
        u64 sum=1469598103934665603UL;
        for(usize i=0;i<length;i++)sum=(sum^file[i])*1099511628211UL;
        if(before==sum)break;
        if(before){terminal_print("Disk returned damaged data: ");terminal_print(path);terminal_print("\n");}
        before=sum;
    }
    free64(file);return rc;
}
void* image_export64(const struct Image64* image,const char* name) {
    if(!image || !exports_valid(image) || !name)return 0;
    unsigned count=*(u16*)(image->base+6);
    for(unsigned i=0;i<count;i++) {
        const u8* e=image->base+8+i*32;unsigned n=0;
        while(n<24 && name[n] && name[n]==e[8+n])n++;
        if(n<24 && !name[n] && !e[8+n])return image->base+*(const u32*)(e+4);
    }
    return 0;
}
/* flags: from when it was loaded. The image of a ring 3 library can be changed by its program. */
static struct {struct Image64 image;char path[256];unsigned refs,generation;int owner,flags;} libs[64];
static int equal(const char* a,const char* b){while(*a && *a==*b){a++;b++;}return *a==*b;}
static int first_flags(const struct Image64* image){return *(const u16*)(image->base+10);}
/* ring3: for a ring 3 program, which reads and runs ring 3 libraries itself. */
extern const u8* kernel_boot_file(const char* path,usize* size) __attribute__((weak));
static int lib_open_for(const char* path,int owner,int ring3) {
    usize size=0;const u8* given=kernel_boot_file?kernel_boot_file(path,&size):0;     /* no disk is mounted yet */
    if(!given&&!fat32_is_file(path))return -1;
    if(!path)return -1;
    usize n=0;while(path[n] && n<255)n++;if(!n || n==255)return -1;
    for(unsigned i=0;i<64;i++)if(libs[i].refs && libs[i].owner==owner && equal(libs[i].path,path)){libs[i].refs++;return (int)(libs[i].generation*128+i+1);}
    for(unsigned i=0;i<64;i++)if(!libs[i].refs) {
        int rc=given?image_from_memory64(given,size,&libs[i].image,2):image_load64(path,&libs[i].image,ring3?1:2);if(rc)return rc;
        if(ring3 && !(first_flags(&libs[i].image)&KLIB_FLAG_RING3)) {
            free64(libs[i].image.allocation);
            if((rc=image_load64(path,&libs[i].image,2)))return rc;
        }
        libs[i].flags=first_flags(&libs[i].image);
        memcpy(libs[i].path,path,n+1);libs[i].refs=1;libs[i].owner=owner;libs[i].generation=(libs[i].generation+1)&0xffffff;
        return (int)(libs[i].generation*128+i+1);
    }
    return -4;
}
int kernel_api_lib_open_owned(const char* path,int owner){return lib_open_for(path,owner,0);}
int kernel_api_lib_open_ring3(const char* path,int owner){return lib_open_for(path,owner,1);}
static int slot(int handle){unsigned i=((unsigned)handle&127)-1;return handle>0 && i<64 && libs[i].refs && libs[i].generation==(unsigned)handle/128?(int)i:-1;}
void* lib_export64(int handle,const char* name) {
    int i=slot(handle);return i<0?0:image_export64(&libs[i].image,name);
}
int kernel_api_lib_slot(u32 i,const char** path) {
    if(i>=64)return -1;
    if(!libs[i].refs || libs[i].owner)return 0;
    *path=libs[i].path;return (int)(libs[i].generation*128+i+1);
}
/* Ring metadata (core/ring3/ring3.h) from the first export entry. */
int kernel_api_lib_flags(int handle){int i=slot(handle);return i<0?-1:libs[i].flags;}
int kernel_api_lib_owner(int handle){int i=slot(handle);return i<0?-2:libs[i].owner;}
/* The flags of one function of a ring 0 library. */
int kernel_api_lib_export_flags(int handle,const void* symbol) {
    int i=slot(handle);if(i<0)return 0;const u8* base=libs[i].image.base;
    for(unsigned j=0,n=*(const u16*)(base+6);j<n;j++)if(base+*(const u32*)(base+8+j*32+4)==(const u8*)symbol)return *(const u16*)(base+8+j*32+2);
    return 0;
}
int lib_close64(int handle) {int i=slot(handle);if(i<0)return -1;if(!--libs[i].refs){free64(libs[i].image.allocation);memset(&libs[i].image,0,sizeof(libs[i].image));}return 0;}
int lib_open64(const char* path){return kernel_api_lib_open_owned(path,0);}
void kernel_api_lib_release_owner(int owner) {
    if(owner<=0)return;
    for(unsigned i=0;i<64;i++)if(libs[i].refs && libs[i].owner==owner) {
        libs[i].refs=0;free64(libs[i].image.allocation);memset(&libs[i].image,0,sizeof(libs[i].image));
    }
}
int kernel_api_lib_open(const char* path){return lib_open64(path);}
const char* kernel_api_lib_containing(usize address,usize* base) {
    for(unsigned i=0;i<64;i++) {
        usize start=(usize)libs[i].image.base;
        if(libs[i].refs&&start&&address>=start&&address-start<libs[i].image.size){if(base)*base=start;return libs[i].path;}
    }
    return 0;
}
void* kernel_api_lib_get_export(int handle,const char* name){return lib_export64(handle,name);}
int kernel_api_lib_close(int handle){return lib_close64(handle);}
