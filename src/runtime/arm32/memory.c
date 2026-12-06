#include <stddef.h>
#include <stdint.h>
#include <math.h>
/* Freestanding AEABI helpers used by compiler-generated structure copies. */
__attribute__((weak)) void* memcpy(void* d,const void* s,size_t n) {
    unsigned char* out=d;const unsigned char* in=s;while(n--)*out++=*in++;return d;
}
__attribute__((weak)) void* memset(void* d,int c,size_t n) {
    unsigned char* out=d;while(n--)*out++=(unsigned char)c;return d;
}
__attribute__((weak)) void* memmove(void* d,const void* s,size_t n) {
    unsigned char* out=d;const unsigned char* in=s;
    if(out<in)while(n--)*out++=*in++;
    else while(n){--n;out[n]=in[n];}return d;
}
void __aeabi_memcpy(void* d,const void* s,size_t n){memcpy(d,s,n);}
void __aeabi_memcpy4(void* d,const void* s,size_t n){memcpy(d,s,n);}
void __aeabi_memcpy8(void* d,const void* s,size_t n){memcpy(d,s,n);}
void __aeabi_memset(void* d,size_t n,int c){memset(d,c,n);}
void __aeabi_memset4(void* d,size_t n,int c){memset(d,c,n);}
void __aeabi_memset8(void* d,size_t n,int c){memset(d,c,n);}
void __aeabi_memclr(void* d,size_t n){memset(d,0,n);}
void __aeabi_memclr4(void* d,size_t n){memset(d,0,n);}
void __aeabi_memclr8(void* d,size_t n){memset(d,0,n);}
void __aeabi_memmove(void* d,const void* s,size_t n){memmove(d,s,n);}
void __aeabi_memmove4(void* d,const void* s,size_t n){memmove(d,s,n);}
void __aeabi_memmove8(void* d,const void* s,size_t n){memmove(d,s,n);}
/* Match the newlib header's classification constants, not another libm ABI. */
int __fpclassifyd(double value) {
    union {double f;uint64_t bits;} v={value};
    uint64_t fraction=v.bits&0xfffffffffffffULL;unsigned exponent=(unsigned)(v.bits>>52)&2047;
    return exponent==2047?(fraction?FP_NAN:FP_INFINITE):exponent?FP_NORMAL:fraction?FP_SUBNORMAL:FP_ZERO;
}
int __fpclassifyf(float value) {
    union {float f;uint32_t bits;} v={value};
    unsigned fraction=v.bits&0x7fffff,exponent=(v.bits>>23)&255;
    return exponent==255?(fraction?FP_NAN:FP_INFINITE):exponent?FP_NORMAL:fraction?FP_SUBNORMAL:FP_ZERO;
}
