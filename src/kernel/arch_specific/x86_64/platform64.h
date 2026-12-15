#ifndef SDOS_PLATFORM64_H
#define SDOS_PLATFORM64_H
#include "user_api.h"
typedef unsigned long u64;
void print64(const char* text);
void put64(char c);
void hex64(u64 value);
void* alloc64(usize size);
void free64(void* memory);
void* realloc64(void* memory,usize size);
int lib_open64(const char* path);
void* lib_export64(int handle,const char* name);
int lib_close64(int handle);
struct Image64 {void* allocation;u8* base;usize size;void* entry;u32 flags; /* ELF e_flags (ring metadata) */};
int image_load64(const char* path,struct Image64* image,int library);
int image_from_memory64(const void* data,usize length,struct Image64* image,int library);
void* image_export64(const struct Image64* image,const char* name);
void usb_disks_init64(void);
static inline void out8(unsigned short port,unsigned char value){__asm__ volatile("outb %0,%1"::"a"(value),"Nd"(port));}
static inline unsigned char in8(unsigned short port){unsigned char v;__asm__ volatile("inb %1,%0":"=a"(v):"Nd"(port));return v;}
#endif
