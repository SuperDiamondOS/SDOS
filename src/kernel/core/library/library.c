#include "kernel_api.h"
#include "fat32.h"

#define LIB_COUNT 64U
#define LIB_PATH_SIZE 256U
/* No library size policy: a library may use as much heap as is free. This only
   keeps 32-bit offset/size arithmetic (and size+alignment) from wrapping. */
#define LIB_LIMIT 0xF0000000U
#define LIB_ALIGNMENT 4096U        /* at least; more if a section asks for it */
#define LIB_ALIGNMENT_MAX 65536U

/* Positive handles include a generation, so a stale close cannot unload a
   different library which later reuses the same table entry. */
struct Library {
    u32 generation, references;
    int owner, flags;
    u8* allocation;
    u8* base;
    usize size;
    char path[LIB_PATH_SIZE];
};
static struct Library libraries[LIB_COUNT];

static u16 read16(const u8* p) { return (u16)(p[0] | ((u16)p[1] << 8)); }
static u32 read32(const u8* p) { return (u32)read16(p) | ((u32)read16(p + 2) << 16); }
static void write32(u8* p, u32 n) { for (u32 i=0;i<4;i++) p[i]=(u8)(n>>(i*8)); }
static void zero(void* p, usize n) { u8* b=p; while(n--) *b++=0; }
static void copy(void* to,const void* from,usize n) { u8* a=to;const u8* b=from;while(n--)*a++=*b++; }
static int fits(usize start,usize length,usize capacity) { return start<=capacity && length<=capacity-start; }
static int equal(const char* a,const char* b) { while(*a && *a==*b){a++;b++;}return *a==*b; }
static int equal_path(const char* a,const char* b) {
    for(;;a++,b++) {char x=*a,y=*b;if(x>='a' && x<='z')x-=32;if(y>='a' && y<='z')y-=32;if(x!=y)return 0;if(!x)return 1;}
}

/* A file the loader left in memory, while no disk is mounted yet (services.c). */
extern const u8* kernel_boot_file(const char* path,usize* size) __attribute__((weak));

static int canonical_path(const char* input,char out[LIB_PATH_SIZE]) {
    usize used=1;
    if(!input || !*input) return 0;
    out[0]='/';
    while(*input) {
        const char* part; usize length=0;
        while(*input=='/' || *input=='\\') input++;
        part=input;
        while(*input && *input!='/' && *input!='\\') {input++;length++;}
        if(!length || (length==1 && part[0]=='.')) continue;
        if(length==2 && part[0]=='.' && part[1]=='.') {
            while(used>1 && out[used-1]!='/') used--;
            if(used>1) used--;
            continue;
        }
        if(used>1) {if(used+1>=LIB_PATH_SIZE)return 0;out[used++]='/';}
        if(length>=LIB_PATH_SIZE-used) return 0;
        for(usize i=0;i<length;i++) out[used++]=part[i];
    }
    out[used]=0;
    return used>1;
}

static int elf_size(const u8* file,usize length,usize* result,usize* align) {
    *align=LIB_ALIGNMENT;
#ifdef SDOS_ARM32
    const u16 machine=40;
#else
    const u16 machine=3;
#endif
    if(length<52 || file[4]!=1 || file[5]!=1 || file[6]!=1 || read16(file+18)!=machine ||
       (read16(file+16)!=2 && read16(file+16)!=3)) return 0;
    u32 offset=read32(file+32);u16 stride=read16(file+46),count=read16(file+48);
    if(stride<40 || !count || !fits(offset,(usize)stride*count,length)) return 0;
    usize end=0;
    for(u32 i=0;i<count;i++) {
        const u8* s=file+offset+i*stride;
        if(!(read32(s+8)&2))continue;
        u32 address=read32(s+12),size=read32(s+20),alignment=read32(s+32);
        if(!fits(address,size,LIB_LIMIT) || alignment>LIB_ALIGNMENT_MAX ||
           (alignment && ((alignment&(alignment-1)) || (address&(alignment-1)))))return 0;
        if(read32(s+4)!=8 && !fits(read32(s+16),size,length))return 0;
        if(address+size>end)end=address+size;
        if(alignment>*align)*align=alignment;
    }
    *result=end;return end>=8;
}

static int load_elf(const u8* file,usize length,u8* base,usize image_size) {
    u32 offset=read32(file+32);u16 stride=read16(file+46),count=read16(file+48);
    zero(base,image_size);
    for(u32 i=0;i<count;i++) {
        const u8* s=file+offset+i*stride;
        if((read32(s+8)&2) && read32(s+4)!=8)
            copy(base+read32(s+12),file+read32(s+16),read32(s+20));
    }
#ifdef SDOS_ARM32
    /* LLD's static --emit-relocs retains GOT_PREL uses, but does not emit
       ABS32 records for the synthesized GOT slots. Keep that table separate
       and relocate its internal addresses once, before processing uses. */
    u16 names_index=read16(file+50);
    if(names_index>=count)return 0;
    const u8* names=file+offset+names_index*stride;
    u32 names_offset=read32(names+16),names_size=read32(names+20);
    if(!fits(names_offset,names_size,length))return 0;
    for(u32 i=0;i<count;i++) {
        const u8* s=file+offset+i*stride;u32 name=read32(s);
        if(!(read32(s+8)&2)||!fits(name,5,names_size))continue;
        const u8* n=file+names_offset+name;
        if(n[0]!='.'||n[1]!='g'||n[2]!='o'||n[3]!='t'||n[4])continue;
        u32 address=read32(s+12),bytes=read32(s+20);
        if(bytes%4||!fits(address,bytes,image_size))return 0;
        for(u32 j=0;j<bytes;j+=4) {
            u32 value=read32(base+address+j);
            if(value>=image_size)return 0;
            write32(base+address+j,value+(u32)(usize)base);
        }
    }
#endif
    for(u32 i=0;i<count;i++) {
        const u8* s=file+offset+i*stride;
        if(read32(s+4)!=9)continue;
        u32 where=read32(s+16),size=read32(s+20),target=read32(s+28),entry=read32(s+36);
        u32 symbols=read32(s+24);
        if(target>=count || symbols>=count || entry<8 || size%entry || !fits(where,size,length))return 0;
        const u8* t=file+offset+target*stride;
        if(!(read32(t+8)&2))continue;
        const u8* sym=file+offset+symbols*stride;
        u32 symoff=read32(sym+16),symsize=read32(sym+20),syment=read32(sym+36);
        if(syment<16 || !fits(symoff,symsize,length))return 0;
        for(u32 j=0;j<size;j+=entry) {
            const u8* r=file+where+j;u32 address=read32(r),info=read32(r+4),type=info&255;
            if(type==0)continue;
            u32 symindex=info>>8;
            if(!fits(address,4,image_size) || address<read32(t+12) ||
               !fits(address-read32(t+12),4,read32(t+20)) || symindex>=symsize/syment)return 0;
            const u8* symbol=file+symoff+symindex*syment;
            u16 section=read16(symbol+14);
#ifdef SDOS_ARM32
            if(type==40)continue; /* R_ARM_V4BX: already linked for ARMv7. */
            if(section==0 || (section>=count && section!=0xfff1))return 0;
            if(type==2) {
                if(section!=0xfff1)write32(base+address,read32(base+address)+(u32)(usize)base);
            } else if(type==3) {
                if(section==0xfff1)write32(base+address,read32(base+address)-(u32)(usize)base);
            } else if(type==28 || type==29 || type==42 || type==96) {
                /* CALL/JUMP24/PREL31/GOT_PREL move with their target/table. */
                if(section==0xfff1)return 0;
            } else return 0;
#else
            if(type==8) {write32(base+address,read32(base+address)+(u32)(usize)base);continue;}
            /* An optional (weak) function that nobody provides is address 0. */
            if(section==0 && symbol[12]>>4==2 && read32(symbol+4)==0)section=0xfff1;
            if(section==0 || (section>=count && section!=0xfff1))return 0;
            if(type==1) {
                if(section!=0xfff1)write32(base+address,read32(base+address)+(u32)(usize)base);
            } else if(type==2) {
                /* Relative references to absolute symbols change with P. */
                if(section==0xfff1)write32(base+address,read32(base+address)-(u32)(usize)base);
            } else return 0;
#endif
        }
    }
    return 1;
}

static int validate_exports(const u8* base,usize size) {
    if(size<8 || base[0]!='K' || base[1]!='L' || base[2]!='I' || base[3]!='B' || read16(base+4)!=2)return 0;
    u32 count=read16(base+6),table=8+count*32;
    if(!count || table>size)return 0;
    for(u32 i=0;i<count;i++) {
        const u8* e=base+8+i*32;u32 code=read32(e+4),n=0;
        while(n<24 && e[8+n])n++;
        if(n==0 || n==24 || code<table || code>=size)return 0;
    }
    return 1;
}

#if defined(SDOS_ARM32) || !defined(SDOS_X86_64)
/* Apps share the validated library relocation path; the caller owns allocation
   until app return. Only aligned entries in executable sections are accepted.
   i686 and arm32 apps are ELF images linked at 0: each one gets its own heap
   allocation sized to the image, so there is no fixed app slot or size. */
int kernel_api_load_app_image_at(const char* path,void** allocation,user_entry_t* entry,usize* image_base,usize* image_size) {
    usize length=0,got=0,size=0,align=LIB_ALIGNMENT;
    *allocation=0;*entry=0;
    if(image_base)*image_base=0;
    if(image_size)*image_size=0;
    if(fat32_get_file_size(path,&length) || length<52 || length>LIB_LIMIT)return -1;
    u8* file=kernel_api_mem_alloc(length);
    if(!file)return -2;
    if(fat32_read_file(path,file,length,&got) || got!=length ||
       read32(file)!=0x464c457f || !elf_size(file,length,&size,&align)) {
        kernel_api_mem_free(file);return -3;
    }
    u8* memory=kernel_api_image_alloc(size+align-1);
    if(!memory){kernel_api_mem_free(file);return -2;}
    u8* base=(u8*)(((usize)memory+align-1)&~(align-1));
    u32 pc=read32(file+24),offset=read32(file+32);int executable=0;
    u16 stride=read16(file+46),count=read16(file+48);
    for(u32 i=0;i<count;i++) {
        const u8* s=file+offset+i*stride;u32 start=read32(s+12),bytes=read32(s+20);
        if((read32(s+8)&6)==6 && pc>=start && pc-start<bytes)executable=1;
    }
    int ok=executable && !(pc&3) && load_elf(file,length,base,size) && read32(base)!=0x42494c4b;
    kernel_api_mem_free(file);
    if(!ok){kernel_api_mem_free(memory);return -3;}
    *allocation=memory;*entry=(user_entry_t)(base+pc);
    if(image_base)*image_base=(usize)base;
    if(image_size)*image_size=size;
    return 0;
}
int kernel_api_load_app_image(const char* path,void** allocation,user_entry_t* entry) {
    return kernel_api_load_app_image_at(path,allocation,entry,0,0);
}
#endif

static struct Library* lookup(int handle) {
    u32 slot=((u32)handle&255U);
    if(handle<=0 || !slot || slot>LIB_COUNT)return 0;
    struct Library* lib=&libraries[slot-1];
    return lib->references && lib->generation==((u32)handle>>8)?lib:0;
}

/* Errors distinguish bad paths, I/O, handle exhaustion, allocation failure,
   invalid ELF/KLIB data and reference overflow. No fixed load address. */
int kernel_api_lib_open_owned(const char* path,int owner) {
    usize length=0,got=0,image_size,align=LIB_ALIGNMENT;
    const u8* given=kernel_boot_file?kernel_boot_file(path,&length):0;
    if(!given&&!fat32_is_file(path))return -1;
    char normalized[LIB_PATH_SIZE];int free_slot=-1;
    if(!canonical_path(path,normalized))return -1;
    for(u32 i=0;i<LIB_COUNT;i++) {
        struct Library* lib=&libraries[i];
        if(lib->references && lib->owner==owner && equal_path(lib->path,normalized)) {
            if(lib->references==0xffffffffU)return -6;
            lib->references++;
            return (int)((lib->generation<<8)|(i+1));
        }
        if(!lib->references && free_slot<0)free_slot=(int)i;
    }
    if(free_slot<0)return -3;
    if(!given&&fat32_get_file_size(normalized,&length)!=0)return -2;
    if(length<8 || length>LIB_LIMIT)return -5;
    u8* staged=kernel_api_mem_alloc(length);
    if(!staged)return -4;
    if(given)copy(staged,given,length);
    else if(fat32_read_file(normalized,staged,length,&got)!=0 || got!=length){kernel_api_mem_free(staged);return -2;}
    int elf=staged[0]==0x7f && staged[1]=='E' && staged[2]=='L' && staged[3]=='F';
#ifdef SDOS_ARM32
    /* A raw legacy KLIB has no machine tag; never execute x86 bytes on ARM. */
    if(!elf){kernel_api_mem_free(staged);return -5;}
#endif
    image_size=length;
    if(elf && !elf_size(staged,length,&image_size,&align)){kernel_api_mem_free(staged);return -5;}
    /* Kernel modules (LIB_OWNER_KERNEL) stay out of reach of ring 3 apps. */
    u8* allocation=owner<0?kernel_api_mem_alloc(image_size+align-1):
        kernel_api_image_alloc(image_size+align-1);
    if(!allocation){kernel_api_mem_free(staged);return -4;}
    u8* base=(u8*)(((usize)allocation+align-1)&~(align-1));
    int valid;
    if(elf)valid=load_elf(staged,length,base,image_size);
    else {copy(base,staged,length);valid=1;}
    kernel_api_mem_free(staged);
    if(!valid || !validate_exports(base,image_size)){kernel_api_mem_free(allocation);return -5;}
    struct Library* lib=&libraries[free_slot];
    lib->generation=(lib->generation+1)&0x7fffffU;
    if(!lib->generation)lib->generation=1;
    lib->flags=read16(base+10);      /* from now on its program can change the image */
    lib->allocation=allocation;lib->base=base;lib->size=image_size;
    for(usize i=0;;i++){lib->path[i]=normalized[i];if(!normalized[i])break;}
    lib->references=1;
    lib->owner=owner;
    return (int)((lib->generation<<8)|((u32)free_slot+1));
}

int kernel_api_lib_open(const char* path) {return kernel_api_lib_open_owned(path,0);}
#ifndef SDOS_ARM32
/* A driver file BOOT2 has put into memory: gives it memory of its own, for good.
   Returns its export table, or 0. */
u8* kernel_api_lib_place(const u8* file,usize length,usize* size) {
    usize align;
    if(length<52 || read32(file)!=0x464c457f || !elf_size(file,length,size,&align))return 0;
    u8* allocation=kernel_api_mem_alloc(*size+align-1);
    if(!allocation)return 0;
    u8* base=(u8*)(((usize)allocation+align-1)&~(align-1));
    if(load_elf(file,length,base,*size) && validate_exports(base,*size))return base;
    kernel_api_mem_free(allocation);return 0;
}
#endif
const char* kernel_api_lib_containing(usize address,usize* base) {
    for(u32 i=0;i<LIB_COUNT;i++) {
        struct Library* lib=&libraries[i];
        if(lib->references&&address>=(usize)lib->base&&address-(usize)lib->base<lib->size){if(base)*base=(usize)lib->base;return lib->path;}
    }
    return 0;
}
void kernel_api_lib_release_owner(int owner) {
    if(owner<=0)return;
    for(u32 i=0;i<LIB_COUNT;i++) if(libraries[i].references && libraries[i].owner==owner) {
        libraries[i].references=0;
        kernel_api_mem_free(libraries[i].allocation);
        libraries[i].allocation=libraries[i].base=0;
        libraries[i].size=0;libraries[i].path[0]=0;
    }
}

void* kernel_api_lib_get_export(int handle,const char* name) {
    struct Library* lib=lookup(handle);
    if(!lib || !name || !validate_exports(lib->base,lib->size))return 0;
    u32 count=read16(lib->base+6);
    for(u32 i=0;i<count;i++) {
        const u8* e=lib->base+8+i*32;
        if(equal((const char*)e+8,name))return lib->base+read32(e+4);
    }
    return 0;
}

int kernel_api_lib_slot(u32 slot,const char** path) {
    if(slot>=LIB_COUNT)return -1;
    struct Library* lib=&libraries[slot];
    if(!lib->references || lib->owner)return 0;
    *path=lib->path;return (int)((lib->generation<<8)|(slot+1));
}

/* Ring metadata (core/ring3/ring3.h) from the first export entry; -1 for a
   stale handle. Every entry carries the same flags (src/build/build.py). */
int kernel_api_lib_flags(int handle) {
    struct Library* lib=lookup(handle);
    return lib?(int)lib->flags:-1;
}
int kernel_api_lib_open_ring3(const char* path,int owner) {return kernel_api_lib_open_owned(path,owner);}
int kernel_api_lib_owner(int handle) {struct Library* lib=lookup(handle);return lib?lib->owner:-2;}
int kernel_api_lib_export_flags(int handle,const void* symbol) {
    struct Library* lib=lookup(handle);
    if(!lib || !validate_exports(lib->base,lib->size))return 0;
    for(u32 i=0,n=read16(lib->base+6);i<n;i++)if(lib->base+read32(lib->base+8+i*32+4)==(const u8*)symbol)return read16(lib->base+8+i*32+2);
    return 0;
}

int kernel_api_lib_close(int handle) {
    struct Library* lib=lookup(handle);
    if(!lib)return -1;
    if(--lib->references)return 0;
    kernel_api_mem_free(lib->allocation);
    lib->allocation=lib->base=0;lib->size=0;lib->path[0]=0;
    return 0;
}
