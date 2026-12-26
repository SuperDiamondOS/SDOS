#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/kernel/core/library/library.c"

void* kernel_api_mem_alloc(usize size){return malloc(size);}
void* kernel_api_image_alloc(usize size){return malloc(size);}
void kernel_api_mem_free(void* p){free(p);}
int fat32_get_file_size(const char* path,usize* size) {
    FILE* f=fopen(path,"rb");if(!f)return -1;
    fseek(f,0,SEEK_END);*size=(usize)ftell(f);fclose(f);return 0;
}
int fat32_read_file(const char* path,void* p,usize capacity,usize* got) {
    FILE* f=fopen(path,"rb");if(!f)return -1;
    *got=fread(p,1,capacity,f);fclose(f);return 0;
}
int fat32_is_file(const char* path){FILE* f=fopen(path,"rb");if(f)fclose(f);return f!=0;}
int main(int argc,char** argv) {
    for(int i=1;i<argc;i++) {
        const char* p=argv[i];usize size=0,image_size=0,got=0,align=0;
        if(fat32_get_file_size(p,&size))return 1;
        u8* file=malloc(size);
        if(!file||fat32_read_file(p,file,size,&got)||got!=size||!elf_size(file,size,&image_size,&align)) {
            fprintf(stderr,"Invalid ARM ELF: %s\n",p);return 1;
        }
        u8* base=malloc(image_size);
        if(!base||!load_elf(file,size,base,image_size)) {
            fprintf(stderr,"ARM relocation failed: %s\n",p);return 1;
        }
        if(strstr(p,".LIB")&&!validate_exports(base,image_size)) {
            fprintf(stderr,"ARM exports failed: %s\n",p);return 1;
        }
        free(base);free(file);
    }
    printf("PASS: actual ARM loader validated %d ELF apps/libraries\n",argc-1);
    return 0;
}
