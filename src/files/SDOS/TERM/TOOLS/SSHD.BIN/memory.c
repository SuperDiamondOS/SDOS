#include <stddef.h>
#include "bearssl.h"
void* memcpy(void* d,const void* s,size_t n){unsigned char* p=d;const unsigned char* q=s;while(n--)*p++=*q++;return d;}
void* memset(void* d,int v,size_t n){unsigned char* p=d;while(n--)*p++=(unsigned char)v;return d;}
void* memmove(void* d,const void* s,size_t n){unsigned char* p=d;const unsigned char* q=s;if(p<q)while(n--)*p++=*q++;else while(n){--n;p[n]=q[n];}return d;}
int memcmp(const void* a,const void* b,size_t n){const unsigned char* p=a;const unsigned char* q=b;while(n--){if(*p!=*q)return *p<*q?-1:1;p++;q++;}return 0;}
size_t strlen(const char* s){size_t n=0;while(s[n])n++;return n;}
/* Entropy is always explicitly injected by the caller before reset. */
br_prng_seeder br_prng_seeder_system(const char** name){(void)name;return 0;}
