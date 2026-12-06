#include "video_lib.h"
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <math.h>
#include "libavutil/log.h"
#include <stdio.h>
#include <time.h>
#include <sys/time.h>
#include <iconv.h>
static char last_error[192];
const char* h264_last_error_impl(void) {return last_error;}

extern const struct KernelApi* h264_allocator_api;
void* h264_abort_target[16];
int h264_abort_armed;
void abort(void) {
    if(h264_abort_armed) sdos_context_restore(h264_abort_target,1);
    __builtin_trap();
}
static int runtime_errno;
int* __errno_location(void) {return &runtime_errno;}
#ifdef SDOS_ARM32
int* __errno(void) {return &runtime_errno;}
long long llrint(double value) {return (long long)rint(value);}
long lrint(double value) {return (long)rint(value);}
long lrintf(float value) {return (long)rint((double)value);}
float cbrtf(float value) {return (float)cbrt((double)value);}
float roundf(float value) {return (float)round((double)value);}
float truncf(float value) {return (float)trunc((double)value);}
void __assert_func(const char* file,int line,const char* function,const char* expression) {
    (void)file;(void)line;(void)function;(void)expression;abort();
}
#endif
void* memcpy(void* dst,const void* src,size_t n) {
    unsigned char* d=dst;const unsigned char* s=src;
    for(size_t i=0;i<n;i++)d[i]=s[i];
    return dst;
}
void* memset(void* dst,int c,size_t n) {
    unsigned char* d=dst;for(size_t i=0;i<n;i++)d[i]=(unsigned char)c;return dst;
}
void* memmove(void* dst,const void* src,size_t n) {
    unsigned char* d=dst;const unsigned char* s=src;
    if(d<s)for(size_t i=0;i<n;i++)d[i]=s[i];
    else while(n){--n;d[n]=s[n];}
    return dst;
}
int memcmp(const void* a,const void* b,size_t n) {
    const unsigned char* x=a;const unsigned char* y=b;
    for(size_t i=0;i<n;i++)if(x[i]!=y[i])return x[i]-y[i];
    return 0;
}
void* memchr(const void* s,int c,size_t n) {
    const unsigned char* p=s;while(n--)if(*p++==(unsigned char)c)return (void*)(p-1);return 0;
}
size_t strlen(const char* s) {size_t n=0;while(s[n])n++;return n;}
int strcmp(const char* a,const char* b) {while(*a && *a==*b){a++;b++;}return (unsigned char)*a-(unsigned char)*b;}
int strncmp(const char* a,const char* b,size_t n) {
    while(n && *a && *a==*b){a++;b++;n--;}return n?(unsigned char)*a-(unsigned char)*b:0;
}
char* strcpy(char* d,const char* s) {char* start=d;while((*d++=*s++));return start;}
char* strchr(const char* s,int c) {do{if(*s==(char)c)return (char*)s;}while(*s++);return 0;}
char* strstr(const char* s,const char* needle) {size_t n=strlen(needle);do{if(!strncmp(s,needle,n))return (char*)s;}while(*s++);return 0;}
size_t strspn(const char* s,const char* set) {size_t n=0;while(s[n] && strchr(set,s[n]))n++;return n;}
size_t strcspn(const char* s,const char* set) {size_t n=0;while(s[n] && !strchr(set,s[n]))n++;return n;}

struct Allocation {void* base;size_t size;};
int posix_memalign(void** out,size_t align,size_t size) {
    if(align<sizeof(void*) || (align&(align-1)))return EINVAL;
    if(!h264_allocator_api || size>0x7fffffffU-align-sizeof(struct Allocation))return ENOMEM;
    void* base=h264_allocator_api->mem_alloc(size+align+sizeof(struct Allocation));
    if(!base)return ENOMEM;
    uintptr_t at=((uintptr_t)base+sizeof(struct Allocation)+align-1)&~(align-1);
    struct Allocation* h=(struct Allocation*)at-1;h->base=base;h->size=size;
    *out=(void*)at;return 0;
}
void* malloc(size_t n) {void* p=0;if(posix_memalign(&p,32,n?n:1))errno=ENOMEM;return p;}
void free(void* p) {if(p)h264_allocator_api->mem_free(((struct Allocation*)p-1)->base);}
void* realloc(void* old,size_t n) {
    if(!n){free(old);return 0;}void* p=malloc(n);if(!p)return 0;
    if(old){size_t size=((struct Allocation*)old-1)->size;memcpy(p,old,size<n?size:n);free(old);}return p;
}
void* calloc(size_t n,size_t size) {if(size && n>0x7fffffffU/size)return 0;void* p=malloc(n*size);if(p)memset(p,0,n*size);return p;}
int abs(int n) {return n<0?-n:n;}
long long llabs(long long n) {return n<0?-n:n;}
void* bsearch(const void* key,const void* base,size_t n,size_t size,int (*cmp)(const void*,const void*)) {
    const char* p=base;
    while(n){size_t half=n/2;const void* at=p+half*size;int c=cmp(key,at);
        if(!c)return (void*)at;
        if(c<0)n=half;else{p=(const char*)at+size;n-=half+1;}}
    return 0;
}
static int space(int c) {return c==' ' || (c>=9 && c<=13);}
static unsigned long long number(const char* str,char** end,int base,int* negative) {
    const char* p=str;while(space(*p))p++;*negative=*p=='-';if(*p=='-' || *p=='+')p++;
    if(base && (base<2 || base>36)){errno=EINVAL;if(end)*end=(char*)str;return 0;}
    if((base==0 || base==16) && p[0]=='0' && (p[1]=='x'||p[1]=='X') &&
       ((p[2]>='0'&&p[2]<='9')||(p[2]>='a'&&p[2]<='f')||(p[2]>='A'&&p[2]<='F'))){base=16;p+=2;}
    if(!base)base=*p=='0'?8:10;
    const char* start=p;unsigned long long v=0;int overflow=0;
    for(;;p++) {
        int c=*p,d=c>='0'&&c<='9'?c-'0':c>='a'&&c<='z'?c-'a'+10:c>='A'&&c<='Z'?c-'A'+10:99;
        if(d>=base)break;
        if(v>(~0ULL-(unsigned)d)/(unsigned)base)overflow=1;
        else v=v*(unsigned)base+(unsigned)d;
    }
    if(end)*end=(char*)(p==start?str:p);
    if(overflow){errno=ERANGE;return ~0ULL;}return v;
}
unsigned long long strtoull(const char* s,char** end,int base) {int neg;unsigned long long n=number(s,end,base,&neg);return neg?0ULL-n:n;}
long long strtoll(const char* s,char** end,int base) {
    int neg;unsigned long long n=number(s,end,base,&neg),max=0x7fffffffffffffffULL;
    if(n>max+(unsigned)neg){errno=ERANGE;return neg?(-9223372036854775807LL-1):9223372036854775807LL;}
    return neg?(long long)(0ULL-n):(long long)n;
}
unsigned long strtoul(const char* s,char** end,int base) {
    int neg;unsigned long long n=number(s,end,base,&neg);
    if(n>0xffffffffULL){errno=ERANGE;return 0xffffffffUL;}return neg?0UL-(unsigned long)n:(unsigned long)n;
}
long strtol(const char* s,char** end,int base) {
    long long n=strtoll(s,end,base);if(n>2147483647LL){errno=ERANGE;return 2147483647L;}
    if(n<(-2147483647LL-1)){errno=ERANGE;return -2147483647L-1;}return (long)n;
}
double strtod(const char* s,char** end) {
    const char* p=s;while(space(*p))p++;int neg=*p=='-';if(*p=='+'||*p=='-')p++;
    if(!strncmp(p,"nan",3)||!strncmp(p,"NAN",3)){if(end)*end=(char*)p+3;return NAN;}
    if(!strncmp(p,"inf",3)||!strncmp(p,"INF",3)){if(end)*end=(char*)p+3;return neg?-INFINITY:INFINITY;}
    const char* start=p;double v=0,scale=1;int digits=0;
    while(*p>='0'&&*p<='9'){v=v*10+(*p++-'0');digits++;}
    if(*p=='.'){p++;while(*p>='0'&&*p<='9'){scale*=0.1;v+=(*p++-'0')*scale;digits++;}}
    if(!digits){if(end)*end=(char*)s;return 0;}
    if(*p=='e'||*p=='E') {const char* exp=p++;int minus=*p=='-';if(*p=='+'||*p=='-')p++;
        if(*p<'0'||*p>'9')p=exp;else{int n=0;while(*p>='0'&&*p<='9'){if(n<10000)n=n*10+(*p-'0');p++;}
            if(n>4096)n=4096;
            double factor=minus?0.1:10;while(n){if(n&1)v*=factor;factor*=factor;n>>=1;}}}
    (void)start;if(end)*end=(char*)p;return neg?-v:v;
}

/* The decoder has no host environment or stderr. Errors are returned through
   h264_decoder_decode; never issue host filesystem calls from a .LIB. */
char* getenv(const char* name) {(void)name;return 0;}
void av_log(void* ctx,int level,const char* fmt,...) {
    (void)ctx;if(level>AV_LOG_ERROR)return;
    va_list args;va_start(args,fmt);vsnprintf(last_error,sizeof(last_error),fmt,args);va_end(args);
}
void av_vlog(void* ctx,int level,const char* fmt,va_list args) {(void)ctx;if(level<=AV_LOG_ERROR)vsnprintf(last_error,sizeof(last_error),fmt,args);}
void av_log_once(void* ctx,int a,int b,int* state,const char* fmt,...) {(void)ctx;(void)a;(void)b;(void)fmt;*state=1;}
int av_log_get_level(void) {return AV_LOG_QUIET;}
void av_log_set_level(int level) {(void)level;}
const char* av_default_item_name(void* ctx) {return (*(AVClass**)ctx)->class_name;}
AVClassCategory av_default_get_category(void* ctx) {return (*(AVClass**)ctx)->category;}
void avpriv_request_sample(void* ctx,const char* fmt,...) {(void)ctx;(void)fmt;}
void avpriv_report_missing_feature(void* ctx,const char* fmt,...) {
    (void)ctx;va_list args;va_start(args,fmt);vsnprintf(last_error,sizeof(last_error),fmt,args);va_end(args);
}

#define STB_SPRINTF_IMPLEMENTATION
#define STB_SPRINTF_NOUNALIGNED
#include "stb_sprintf.h"
int vsnprintf(char* dst,size_t cap,const char* fmt,va_list args) {
    return stbsp_vsnprintf(dst,cap>0x7fffffffU?0x7fffffff:(int)cap,fmt,args);
}
int snprintf(char* dst,size_t cap,const char* fmt,...) {
    va_list args;va_start(args,fmt);int n=vsnprintf(dst,cap,fmt,args);va_end(args);return n;
}

/* No glibc libm: it uses Linux TLS/stack canaries even in a static archive. */
#ifndef SDOS_ARM32
double fabs(double x) {double r;__asm__("fabs":"=t"(r):"0"(x));return r;}
double sqrt(double x) {double r;__asm__("fsqrt":"=t"(r):"0"(x));return r;}
double sin(double x) {double r;__asm__("fsin":"=t"(r):"0"(x));return r;}
double cos(double x) {double r;__asm__("fcos":"=t"(r):"0"(x));return r;}
double atan2(double y,double x) {double r;__asm__("fpatan":"=t"(r):"0"(x),"u"(y):"st(1)");return r;}
double atan(double x) {return atan2(x,1);}
double asin(double x) {return atan2(x,sqrt(1-x*x));}
double acos(double x) {return atan2(sqrt(1-x*x),x);}
double tan(double x) {return sin(x)/cos(x);}
double log(double x) {double r;__asm__("fldln2; fxch; fyl2x":"=t"(r):"0"(x):"st(1)");return r;}
static double round_mode(double x,unsigned short mode) {
    unsigned short old,cw;double r;__asm__ volatile("fnstcw %0":"=m"(old));
    cw=(old&~0xc00U)|mode;__asm__ volatile("fldcw %0"::"m"(cw));
    __asm__ volatile("frndint":"=t"(r):"0"(x));
    __asm__ volatile("fldcw %0"::"m"(old));return r;
}
double floor(double x) {return round_mode(x,0x400);}
double ceil(double x) {return round_mode(x,0x800);}
double trunc(double x) {return round_mode(x,0xc00);}
double round(double x) {return fabs(x)>=4503599627370496.0?x:copysign(floor(fabs(x)+0.5),x);}
long long llrint(double x) {long long r;__asm__("fistpll %0":"=m"(r):"t"(x):"st");return r;}
double copysign(double x,double y) {
    union {double d;struct {u32 lo,hi;} w;} a={x},b={y};
    a.w.hi=(a.w.hi&0x7fffffffU)|(b.w.hi&0x80000000U);return a.d;
}
double scalbn(double x,int n) {
    double r;__asm__("fscale":"=t"(r):"0"(x),"u"((double)n));return r;
}
double frexp(double x,int* e) {
    union {double d;struct {u32 lo,hi;} w;} v={x};
    int exponent=(v.w.hi>>20)&2047;*e=0;
    if(exponent==2047 || x==0)return x;
    if(!exponent){v.d=x*18014398509481984.0;exponent=(v.w.hi>>20)&2047;*e=-54;}
    *e+=exponent-1022;v.w.hi=(v.w.hi&0x800fffffU)|0x3fe00000U;return v.d;
}
double exp2(double x) {
    if(x>1024)return INFINITY;
    if(x< -1075)return 0;
    if(x!=x)return x;
    double n=floor(x),f=x-n,r;
    __asm__("f2xm1":"=t"(r):"0"(f));return scalbn(r+1,(int)n);
}
double exp(double x) {return exp2(x*1.4426950408889634074);}
double pow(double x,double y) {
    if(y==0 || x==1)return 1;
    if(x==0)return y>0?0:INFINITY;
    if(x<0){if(y!=floor(y))return NAN;double r=exp(y*log(-x));return fmod(fabs(y),2)==1?-r:r;}
    return exp(y*log(x));
}
double fmod(double x,double y) {
    double r;unsigned short status;
    __asm__("1: fprem; fnstsw %%ax; testw $0x400,%%ax; jnz 1b":"=t"(r),"=a"(status):"0"(x),"u"(y));return r;
}
double cosh(double x) {double a=exp(fabs(x));return (a+1/a)*0.5;}
double sinh(double x) {double a=exp(fabs(x));return copysign((a-1/a)*0.5,x);}
double tanh(double x) {double a=exp(-2*fabs(x));return copysign((1-a)/(1+a),x);}
double hypot(double x,double y) {x=fabs(x);y=fabs(y);if(y>x){double a=x;x=y;y=a;}return x?x*sqrt(1+(y/x)*(y/x)):0;}

#endif

int __isoc99_sscanf(const char* s,const char* fmt,...) {
    va_list ap;va_start(ap,fmt);int matched=0;
    while(*fmt) {
        if(space(*fmt)){while(space(*s))s++;fmt++;continue;}
        if(*fmt!='%'){if(*fmt++!=*s++)break;continue;}fmt++;
        if(*fmt=='%'){fmt++;if(*s++!='%')break;continue;}
        int skip=*fmt=='*';if(skip)fmt++;
        unsigned width=0;while(*fmt>='0'&&*fmt<='9')width=width*10+(*fmt++-'0');
        int length=0;while(*fmt=='l'){fmt++;length++;}
        char kind=*fmt++;char* end=0;
        if(kind!='c')while(space(*s))s++;
        if(!*s)break;
        if(kind=='d'||kind=='i'||kind=='u'||kind=='x') {
            long long n=strtoll(s,&end,kind=='x'?16:kind=='i'?0:10);if(end==s)break;
            if(!skip){if(length>=2)*va_arg(ap,long long*)=n;else *va_arg(ap,int*)=(int)n;matched++;}s=end;
        } else if(kind=='f'||kind=='g'||kind=='e') {
            double n=strtod(s,&end);if(end==s)break;
            if(!skip){if(length)*va_arg(ap,double*)=n;else *va_arg(ap,float*)=(float)n;matched++;}s=end;
        } else if(kind=='s'||kind=='c') {
            unsigned n=0,limit=width?width:kind=='c'?1:0x7fffffffU;
            char* out=skip?0:va_arg(ap,char*);
            while(*s && n<limit && (kind=='c'||!space(*s))){if(out)out[n]=*s;s++;n++;}
            if(out){if(kind=='s')out[n]=0;matched++;}
        } else break;
    }
    va_end(ap);return matched;
}
#ifdef SDOS_ARM32
int sscanf(const char*,const char*,...) __attribute__((alias("__isoc99_sscanf")));
#endif
int __xpg_strerror_r(int error,char* out,size_t cap) {snprintf(out,cap,"Error %d",error);return 0;}
int avpriv_open(const char* path,int flags,...) {(void)path;(void)flags;errno=ENOSYS;return -1;}
FILE* avpriv_fopen_utf8(const char* path,const char* mode) {(void)path;(void)mode;errno=ENOSYS;return 0;}
int fclose(FILE* file) {(void)file;return EOF;}
size_t fread(void* ptr,size_t size,size_t count,FILE* file) {(void)ptr;(void)size;(void)count;(void)file;return 0;}
int setvbuf(FILE* f,char* buffer,int mode,size_t size) {(void)f;(void)buffer;(void)mode;(void)size;return -1;}
iconv_t iconv_open(const char* to,const char* from) {(void)to;(void)from;errno=ENOSYS;return (iconv_t)-1;}
int iconv_close(iconv_t cd) {(void)cd;return 0;}
static int leap(int y) {return y%4==0 && (y%100!=0 || y%400==0);}
static int month_days(int y,int m) {static const int d[]={31,28,31,30,31,30,31,31,30,31,30,31};return d[m]+(m==1 && leap(y));}
struct tm* gmtime_r(const time_t* value,struct tm* out) {
    long long days=*value/86400,seconds=*value%86400;if(seconds<0){seconds+=86400;days--;}
    memset(out,0,sizeof(*out));out->tm_hour=(int)(seconds/3600);out->tm_min=(int)(seconds/60%60);out->tm_sec=(int)(seconds%60);
    out->tm_wday=(int)((days+4)%7);if(out->tm_wday<0)out->tm_wday+=7;
    int year=1970;while(days<0){year--;days-= -(365+leap(year));}
    while(days>=365+leap(year)){days-=365+leap(year);year++;}
    out->tm_year=year-1900;out->tm_yday=(int)days;
    while(days>=month_days(year,out->tm_mon)){days-=month_days(year,out->tm_mon);out->tm_mon++;}
    out->tm_mday=(int)days+1;return out;
}
struct tm* localtime_r(const time_t* t,struct tm* out) {return gmtime_r(t,out);}
#ifdef SDOS_ARM32
struct tm* gmtime(const time_t* value){static struct tm result;return gmtime_r(value,&result);}
struct tm* localtime(const time_t* value){return gmtime(value);}
#endif
time_t mktime(struct tm* t) {
    int year=t->tm_year+1900,month=t->tm_mon;long long days=0;
    while(month<0){month+=12;year--;}while(month>11){month-=12;year++;}
    if(year>10000 || year<1){errno=ERANGE;return (time_t)-1;}
    for(int y=1970;y<year;y++)days+=365+leap(y);
    for(int y=year;y<1970;y++)days-=365+leap(y);
    for(int m=0;m<month;m++)days+=month_days(year,m);
    long long secs=(days+t->tm_mday-1)*86400+t->tm_hour*3600+t->tm_min*60+t->tm_sec;
    if(secs>2147483647LL || secs<(-2147483647LL-1)){errno=ERANGE;return (time_t)-1;}
    time_t result=(time_t)secs;gmtime_r(&result,t);return result;
}
int gettimeofday(struct timeval* out,void* zone) {
    (void)zone;struct RtcDateTime rtc;
    if(!h264_allocator_api || !h264_allocator_api->rtc_get_time || h264_allocator_api->rtc_get_time(&rtc)!=0){errno=ENOSYS;return -1;}
    struct tm t={0};t.tm_year=rtc.year+100;t.tm_mon=rtc.month-1;t.tm_mday=rtc.day;
    t.tm_hour=rtc.hour;t.tm_min=rtc.minute;t.tm_sec=rtc.second;
    out->tv_sec=mktime(&t);out->tv_usec=0;return 0;
}
int clock_gettime(clockid_t id,struct timespec* out) {
    if(id!=CLOCK_REALTIME){errno=ENOSYS;return -1;}
    struct timeval tv;if(gettimeofday(&tv,0))return -1;out->tv_sec=tv.tv_sec;out->tv_nsec=0;return 0;
}
clock_t clock(void) {return (clock_t)-1;}
