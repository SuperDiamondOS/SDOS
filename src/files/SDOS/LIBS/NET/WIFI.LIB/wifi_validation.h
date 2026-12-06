#ifndef SDOS_WIFI_VALIDATION_H
#define SDOS_WIFI_VALIDATION_H
#include "wifi.h"
/* Errors may omit a payload, but a present payload must match exactly. */
static inline int wifi_hotspot_result_mismatch(int rc,u32 size,usize expected) {
    return size?size!=expected:rc==0;
}
static inline void wifi_secret_clear(void* data,usize length) {
    volatile u8* p=(volatile u8*)data;
    while(length--)*p++=0;
}
static inline usize wifi_bounded_length(const char* s,usize capacity) {
    usize n=0;if(!s)return capacity;
    while(n<capacity&&s[n])n++;
    return n;
}
static inline int wifi_valid_ssid(const char* s) {
    usize n=wifi_bounded_length(s,33);
    return n>0&&n<=32;
}
static inline int wifi_valid_password(const char* s) {
    usize n=wifi_bounded_length(s,65);
    if(n<8||n>64)return 0;
    for(usize i=0;i<n;i++) {
        u8 c=(u8)s[i];
        if(n==64) {
            if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F')))return 0;
        } else if(c<32||c>126)return 0;
    }
    return 1;
}
#endif
