/* Freestanding memory helpers required by the small BearSSL kernel subset.
   Native kernels with their own runtime provide the strong definitions. */
#include <stddef.h>
__attribute__((weak)) void* memcpy(void* out,const void* in,size_t n){
    unsigned char* d=out;const unsigned char* s=in;while(n--)*d++=*s++;return out;
}
__attribute__((weak)) void* memset(void* out,int value,size_t n){
    unsigned char* d=out;while(n--)*d++=(unsigned char)value;return out;
}
__attribute__((weak)) int memcmp(const void* a,const void* b,size_t n){
    const unsigned char* p=a;const unsigned char* q=b;
    while(n--){if(*p!=*q)return (int)*p-(int)*q;p++;q++;}return 0;
}
__attribute__((weak)) void* memmove(void* out,const void* in,size_t n){
    unsigned char* d=out;const unsigned char* s=in;
    if((__UINTPTR_TYPE__)d<(__UINTPTR_TYPE__)s)return memcpy(out,in,n);
    while(n){n--;d[n]=s[n];}return out;
}
