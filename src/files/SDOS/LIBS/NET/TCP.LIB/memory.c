#include "user_api.h"
#ifndef SDOS_ARM32
/* Structure copies must not pull in a hosted C library on x86. ARM uses the
   builder's shared AEABI memory helpers instead. */
void* memcpy(void* target,const void* source,usize size) {
    u8* d=target;const u8* s=source;while(size--)*d++=*s++;return target;
}
void* memset(void* target,int value,usize size) {
    u8* d=target;while(size--)*d++=(u8)value;return target;
}
#endif
