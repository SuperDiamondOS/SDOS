#include "wifi_driver.h"
void* memcpy(void* d,const void* s,usize n){u8* a=d;const u8* b=s;while(n--)*a++=*b++;return d;}
void* memset(void* d,int v,usize n){u8* a=d;while(n--)*a++=(u8)v;return d;}
int memcmp(const void* a,const void* b,usize n){const u8* x=a,*y=b;while(n--){if(*x!=*y)return *x<*y?-1:1;x++;y++;}return 0;}
