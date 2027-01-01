#include "node_host.h"
#include "heap.h"
#include <stdint.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <sys/time.h>
#include <malloc.h>
#ifdef SDOS_ARM32
#include <math.h>
long lrint(double value){return (long)rint(value);}
#endif

const struct KernelApi* node_api;
void* node_abort_target[16];
int node_abort_armed;
void abort(void){if(node_abort_armed)sdos_context_restore(node_abort_target,1);__builtin_trap();}
void __assert_fail(const char* expression,const char* file,unsigned line,const char* function) {
    (void)file;(void)line;(void)function;
    if(node_api){node_api->print("JavaScript runtime assertion: ");node_api->print(expression);node_api->print("\n");}abort();
}
#ifdef SDOS_ARM32
void __assert_func(const char* file,int line,const char* function,const char* expression) {
    __assert_fail(expression,file,(unsigned)line,function);
}
#endif
void* memset(void* p,int c,size_t n){unsigned char* d=p;for(size_t i=0;i<n;i++)d[i]=(unsigned char)c;return p;}
void* memcpy(void* to,const void* from,size_t n){unsigned char* d=to;const unsigned char* s=from;for(size_t i=0;i<n;i++)d[i]=s[i];return to;}
void* memmove(void* to,const void* from,size_t n){unsigned char* d=to;const unsigned char* s=from;if(d<s)for(size_t i=0;i<n;i++)d[i]=s[i];else while(n){n--;d[n]=s[n];}return to;}
int memcmp(const void* a,const void* b,size_t n){const unsigned char* x=a,*y=b;for(size_t i=0;i<n;i++)if(x[i]!=y[i])return x[i]-y[i];return 0;}
void* memchr(const void* s,int c,size_t n){const unsigned char* p=s;for(size_t i=0;i<n;i++)if(p[i]==(unsigned char)c)return (void*)(p+i);return 0;}
size_t strlen(const char* s){size_t n=0;while(s[n])n++;return n;}
int strcmp(const char* a,const char* b){while(*a && *a==*b){a++;b++;}return (unsigned char)*a-(unsigned char)*b;}
int strncmp(const char* a,const char* b,size_t n){while(n && *a && *a==*b){a++;b++;n--;}return n?(unsigned char)*a-(unsigned char)*b:0;}
char* strchr(const char* p,int c){do{if(*p==(char)c)return (char*)p;}while(*p++);return 0;}
char* strrchr(const char* p,int c){const char* found=0;do{if(*p==(char)c)found=p;}while(*p++);return (char*)found;}
int abs(int n){return n<0?-n:n;}
void* malloc(size_t size){return node_malloc(size);}
void free(void* p){node_free(p);}
size_t malloc_usable_size(void* p){return node_usable_size(p);}
void* realloc(void* p,size_t size){return node_realloc(p,size);}
void* calloc(size_t n,size_t size){if(size && n>0x7fffffffU/size)return 0;void* p=malloc(n*size);if(p)memset(p,0,n*size);return p;}

#define STB_SPRINTF_IMPLEMENTATION
#define STB_SPRINTF_NOUNALIGNED
#include "stb_sprintf.h"
int vsnprintf(char* dst,size_t size,const char* fmt,va_list ap){return stbsp_vsnprintf(dst,size>0x7fffffffU?0x7fffffff:(int)size,fmt,ap);}
int snprintf(char* dst,size_t size,const char* fmt,...){va_list ap;va_start(ap,fmt);int n=vsnprintf(dst,size,fmt,ap);va_end(ap);return n;}
int fprintf(FILE* file,const char* fmt,...){(void)file;char text[1024];va_list ap;va_start(ap,fmt);int n=vsnprintf(text,sizeof(text),fmt,ap);va_end(ap);if(node_api)node_api->print(text);return n;}
static int leap(int y){return y%4==0 && (y%100!=0 || y%400==0);}
static int days_in_month(int y,int m){static const int days[]={31,28,31,30,31,30,31,31,30,31,30,31};return days[m]+(m==1 && leap(y));}
/* The clock chip gives whole seconds and cannot be read for a moment of each. So it is asked
   once a second, and the milliseconds since the last answer are added. */
static long clock_second;static unsigned clock_at;static int clock_known;
static int clock_read(long* out) {
    struct RtcDateTime r;
    if(!node_api || node_api->rtc_get_time(&r) || r.year>37 || r.month<1 || r.month>12)return -1;
    int year=2000+r.year;
    long days=0;for(int y=1970;y<year;y++)days+=365+leap(y);
    for(int m=0;m<r.month-1;m++)days+=days_in_month(year,m);
    *out=((days+r.day-1)*24+r.hour)*3600+r.minute*60+r.second;return 0;
}
int gettimeofday(struct timeval* tv,void* zone) {
    (void)zone;long second;unsigned now=node_milliseconds(),past=now-clock_at;
    if((!clock_known || past>=1000U) && !clock_read(&second)) {
        long difference=second-clock_second-(long)(past/1000U);
        /* Small differences come from the whole seconds: the time goes on without a jump. */
        if(!clock_known || difference>1 || difference<-1){clock_second=second;past=0;}
        else {clock_second+=(long)(past/1000U);past%=1000U;}
        clock_at=now-past;clock_known=1;
    }
    tv->tv_sec=clock_second+(long)(past/1000U);tv->tv_usec=(long)(past%1000U)*1000;
    return clock_known?0:-1;
}
struct tm* localtime_r(const time_t* value,struct tm* out) {
    long days=*value/86400,seconds=*value%86400;if(seconds<0){seconds+=86400;days--;}
    memset(out,0,sizeof(*out));out->tm_hour=(int)(seconds/3600);out->tm_min=(int)(seconds/60%60);out->tm_sec=(int)(seconds%60);
    out->tm_wday=(int)((days+4)%7);if(out->tm_wday<0)out->tm_wday+=7;
    int y=1970;while(days<0){y--;days+=365+leap(y);}while(days>=365+leap(y)){days-=365+leap(y);y++;}
    out->tm_year=y-1900;out->tm_yday=(int)days;
    while(days>=days_in_month(y,out->tm_mon)){days-=days_in_month(y,out->tm_mon);out->tm_mon++;}
    out->tm_mday=(int)days+1;
#ifndef SDOS_ARM32
    out->tm_gmtoff=0;out->tm_zone="UTC";
#endif
    return out;
}
