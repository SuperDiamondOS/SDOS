#include "options.h"
static int eq(const char* a,const char* b) {
    while(*a && *b){char x=*a++,y=*b++;if(x>='A'&&x<='Z')x+=32;if(x!=y)return 0;}
    return !*a && !*b;
}
static int token(const char** in,char* out,unsigned cap) {
    const char* p=*in;unsigned n=0;char quote=0;
    while(*p==' '||*p=='\t')p++;
    if(*p=='"')quote=*p++;
    while(*p && (quote?*p!=quote:(*p!=' '&&*p!='\t'))) {
        if(n+1>=cap)return -1;
        out[n++]=*p++;
    }
    if(quote){if(*p!=quote)return -1;p++;if(*p&&*p!=' '&&*p!='\t')return -1;}
    out[n]=0;*in=p;return (int)n;
}
static int number(const char* s,unsigned lo,unsigned hi,unsigned* out) {
    unsigned n=0;if(!*s)return -1;
    while(*s){if(*s<'0'||*s>'9'||n>hi/10U)return -1;n=n*10U+(unsigned)(*s++-'0');if(n>hi)return -1;}
    if(n<lo)return -1;
    *out=n;return 0;
}
int rec_options(const char* args,struct RecOptions* o) {
    *o=(struct RecOptions){.fps=10,.seconds=10,.width=640,.max_mib=128};
    char name[512],value[32];int n;
    while((n=token(&args,name,sizeof(name)))>0) {
        if(eq(name,"--help")||eq(name,"-h"))return 1;
        if(eq(name,"--foreground")){o->foreground=1;continue;}
        if(eq(name,"--overwrite")){o->overwrite=1;continue;}
        if(eq(name,"-o")) {if(token(&args,o->path,sizeof(o->path))<=0)return -1;continue;}
        if(token(&args,value,sizeof(value))<=0)return -1;
        if(eq(name,"--fps")){if(number(value,1,30,&o->fps))return -1;}
        else if(eq(name,"--seconds")){if(number(value,1,120,&o->seconds))return -1;}
        else if(eq(name,"--delay")){if(number(value,0,30,&o->delay))return -1;}
        else if(eq(name,"--width")){if(number(value,16,1280,&o->width))return -1;o->scale=0;}
        else if(eq(name,"--scale")){if(number(value,1,16,&o->scale))return -1;}
        else if(eq(name,"--max-mib")){if(number(value,1,1024,&o->max_mib))return -1;}
        else return -1;
    }
    if(n<0||o->path[0]!='/')return -1;
    unsigned len=0;while(o->path[len])len++;
    return len>=5 && eq(o->path+len-4,".gif")?0:-1;
}
int rec_dimensions(unsigned sw,unsigned sh,const struct RecOptions* o,unsigned* w,unsigned* h) {
    if(!sw||!sh||sw>32768U||sh>32768U)return -1;
    if(o->scale){*w=sw/o->scale;*h=sh/o->scale;}
    else {*w=sw<o->width?sw:o->width;*h=sh*(*w)/sw;}
    return !*w||!*h||*w>1280U||*h>1024U?-1:0;
}
unsigned rec_delay(unsigned elapsed,unsigned* remainder) {
    unsigned ms=elapsed+*remainder,cs=ms/10U;*remainder=ms%10U;
    return cs?cs:1U;
}
