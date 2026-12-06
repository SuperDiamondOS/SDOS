#ifndef SDOS_FAT_TIME_H
#define SDOS_FAT_TIME_H
#include "fs_metadata.h"

/* BOOT2 has no RTC service. An unavailable clock leaves unknown dates zero. */
extern int kernel_api_rtc_get_time(struct RtcDateTime*) __attribute__((weak));
static int fat_time_valid(const struct FsTimestamp* t) {
    static const u8 days[]={31,28,31,30,31,30,31,31,30,31,30,31};
    if(t->year<1980||t->year>2107||!t->month||t->month>12||!t->day||
       t->hour>23||t->minute>59||t->second>59||t->centisecond>99)return 0;
    unsigned limit=days[t->month-1];
    if(t->month==2&&t->year%4==0&&(t->year%100!=0||t->year%400==0))limit++;
    return t->day<=limit;
}
static u16 fat_time_date(const struct FsTimestamp* t) {
    return (u16)(((t->year-1980)<<9)|(t->month<<5)|t->day);
}
static u16 fat_time_clock(const struct FsTimestamp* t) {
    return (u16)((t->hour<<11)|(t->minute<<5)|(t->second/2));
}
static int fat_time_decode(u16 date,u16 time,u8 fraction,struct FsTimestamp* out) {
    struct FsTimestamp t={(u16)(1980+(date>>9)),(u8)((date>>5)&15),(u8)(date&31),
        (u8)(time>>11),(u8)((time>>5)&63),(u8)((time&31)*2+fraction/100),(u8)(fraction%100)};
    if(fraction>199||!fat_time_valid(&t))return 0;
    *out=t;return 1;
}
static int fat_time_now(struct FsTimestamp* out) {
    struct RtcDateTime rtc;
    if(!kernel_api_rtc_get_time||kernel_api_rtc_get_time(&rtc))return 0;
    struct FsTimestamp t={(u16)(2000+rtc.year),rtc.month,rtc.day,rtc.hour,rtc.minute,rtc.second,0};
    if(!fat_time_valid(&t))return 0;
    *out=t;return 1;
}
static void fat_time_created(u8* entry) {
    struct FsTimestamp t;
    if(!(entry[11]&FAT_ATTR_DIRECTORY))entry[11]|=0x20U;
    if(!fat_time_now(&t))return;
    entry[13]=(u8)((t.second&1U)*100U+t.centisecond);
    write_u16(entry+14,fat_time_clock(&t));
    write_u16(entry+16,fat_time_date(&t));
    write_u16(entry+18,fat_time_date(&t));
    write_u16(entry+22,fat_time_clock(&t));
    write_u16(entry+24,fat_time_date(&t));
}
static void fat_time_modified(u8* entry) {
    struct FsTimestamp t;
    entry[11]|=0x20U;
    if(!fat_time_now(&t))return;
    write_u16(entry+22,fat_time_clock(&t));
    write_u16(entry+24,fat_time_date(&t));
}
#endif
