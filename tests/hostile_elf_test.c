/* Program files that lie about their sizes. The loader runs in ring 0. */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <elf.h>
#include "platform64.h"
#define MOST (64UL*1024*1024)
static void* take(usize n){return n>MOST?0:malloc(n);}
void* alloc64(usize n){return take(n);}
void free64(void* p){free(p);}
void* kernel_api_mem_alloc(usize n){return take(n);}
void kernel_api_mem_free(void* p){free(p);}
void* kernel_api_user_mem_alloc(usize n){return take(n);}
void* kernel_api_image_alloc(usize n){return take(n);}
void* kernel_api_table_alloc(usize n){return take(n);}
void terminal_print(const char* s){volatile usize n=strlen(s);(void)n;}
int fat32_is_file(const char* p){(void)p;return 0;}
int fat32_get_file_size(const char* p,usize* n){(void)p;(void)n;return -1;}
int fat32_read_file(const char* p,void* d,usize n,usize* got){(void)p;(void)d;(void)n;(void)got;return -1;}

/* An exact copy, so that one byte too far is noticed. */
static int load(const u8* file,usize n,int library){
    u8* copy=malloc(n);memcpy(copy,file,n);struct Image64 image;
    int rc=image_from_memory64(copy,n,&image,library);
    if(!rc)free(image.allocation);
    free(copy);return rc;
}
/* 0 null, 1 .text, 2 .bss, 3 .rela.bss, 4 .symtab, 5 .strtab */
struct Object {
    Elf64_Ehdr h;Elf64_Shdr s[6];Elf64_Sym symbols[2];Elf64_Rela move;char names[8];u8 text[0x10000];
};
static struct Object* object(void){
    static struct Object o;memset(&o,0,sizeof(o));
    memcpy(o.h.e_ident,ELFMAG,4);o.h.e_ident[EI_CLASS]=ELFCLASS64;o.h.e_ident[EI_DATA]=ELFDATA2LSB;
    o.h.e_machine=EM_X86_64;o.h.e_type=ET_REL;o.h.e_shentsize=sizeof(Elf64_Shdr);o.h.e_shnum=6;o.h.e_shoff=offsetof(struct Object,s);
    memcpy(o.names,"\0_start",8);memset(o.text,0xc3,sizeof(o.text));
    o.s[1]=(Elf64_Shdr){.sh_type=SHT_PROGBITS,.sh_flags=SHF_ALLOC|SHF_EXECINSTR,.sh_offset=offsetof(struct Object,text),.sh_size=sizeof(o.text),.sh_addralign=1};
    o.s[2]=(Elf64_Shdr){.sh_type=SHT_NOBITS,.sh_flags=SHF_ALLOC|SHF_WRITE,.sh_size=64,.sh_addralign=1};
    o.s[3]=(Elf64_Shdr){.sh_type=SHT_RELA,.sh_offset=offsetof(struct Object,move),.sh_size=sizeof(Elf64_Rela),.sh_entsize=sizeof(Elf64_Rela),.sh_link=4,.sh_info=2};
    o.s[4]=(Elf64_Shdr){.sh_type=SHT_SYMTAB,.sh_offset=offsetof(struct Object,symbols),.sh_size=sizeof(o.symbols),.sh_entsize=sizeof(Elf64_Sym),.sh_link=5};
    o.s[5]=(Elf64_Shdr){.sh_type=SHT_STRTAB,.sh_offset=offsetof(struct Object,names),.sh_size=sizeof(o.names)};
    o.symbols[1]=(Elf64_Sym){.st_name=1,.st_info=ELF64_ST_INFO(STB_GLOBAL,STT_FUNC),.st_shndx=1};
    o.move=(Elf64_Rela){.r_info=ELF64_R_INFO(1,R_X86_64_64)};
    return &o;
}
static int refused(const char* what,struct Object* o,usize n){
    int rc=load((u8*)o,n,0);printf("%s %s\n",rc?"PASS refused:":"FAIL loaded:",what);return !rc;
}
static u32 seed=1;
static u32 next(void){seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return seed;}
int main(int argc,char** argv){
    int which=argc>1?atoi(argv[1]):0;struct Object* o=object();
    if(which==0){int rc=load((u8*)o,sizeof(*o),0);puts(rc?"FAIL a good object is refused":"PASS a good object loads");return rc!=0;}
    if(which==1){o->s[2].sh_size=0UL-0xff00UL;o->s[3].sh_type=SHT_NULL;return refused("sizes that wrap around, first section too large for the image",o,sizeof(*o));}
    if(which==2){
        o->s[1].sh_type=SHT_NOBITS;o->s[1].sh_size=0x100;o->s[2].sh_size=0UL-0x80UL;o->move.r_offset=0x100000;
        return refused("a relocation far outside of the image",o,sizeof(*o));
    }
    if(which==3){
        /* The names are the last bytes of the file, without a 0 at the end. */
        usize text=offsetof(struct Object,text);o->s[1].sh_offset=0;o->s[1].sh_size=64;
        o->symbols[1]=(Elf64_Sym){.st_name=1,.st_info=ELF64_ST_INFO(STB_GLOBAL,STT_FUNC)};memcpy(o->names,"\0_startx",8);
        return refused("names without an end",o,text);
    }
    /* which==4: SECONDS SEED FILE...: damaged copies of real files. */
    usize count=0,taken=0;u32 rounds=(u32)atoi(argv[2]);seed=(u32)atoi(argv[3])|1;
    for(int f=3;f<argc;f++){
        static u8 file[4*1024*1024],work[4*1024*1024];usize n;
        if(f==3){o=object();n=offsetof(struct Object,text)+256;o->s[1].sh_size=256;memcpy(file,o,n);}
        else{FILE* in=fopen(argv[f],"rb");if(!in)return 2;n=fread(file,1,sizeof(file),in);fclose(in);}
        const Elf64_Ehdr* h=(const Elf64_Ehdr*)file;
        for(u32 i=0;i<rounds;i++){
            memcpy(work,file,n);u32 edits=1+next()%4;
            while(edits--){
                /* Mostly headers, symbols and relocations. */
                usize at;u32 kind=next()%8;const Elf64_Shdr* s=(const Elf64_Shdr*)(file+h->e_shoff)+next()%h->e_shnum;
                if(kind<4)at=h->e_shoff+next()%(h->e_shnum*sizeof(Elf64_Shdr));
                else if(kind<7&&s->sh_type!=SHT_NOBITS&&s->sh_size)at=s->sh_offset+next()%s->sh_size;
                else at=next()%n;
                static const u64 odd[]={0,1,7,8,0x7f,0xff,0x7fff,0x7fffffff,0x80000000,0xffffffff,0x100000000,0x7fffffffffffffff,0x8000000000000000,~0UL,~0UL-0xff,~0UL-0xffff};
                if(next()&1){at&=~7UL;u64 v=odd[next()%16]+(next()%3)-1;if(at+8<=n)memcpy(work+at,&v,8);}
                else if(at<n)work[at]^=(u8)(1U<<(next()&7));
            }
            taken+=!load(work,n,f==3?0:(int)(next()&1));count++;
        }
    }
    printf("PASS %lu damaged program files, %lu of them still loaded\n",(unsigned long)count,(unsigned long)taken);return 0;
}
