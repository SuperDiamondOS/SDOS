#ifndef SDOS_TASK_TOOLS_H
#define SDOS_TASK_TOOLS_H
#include "user_api.h"

/* 1000 is one processor, so a program with several threads can have more.
   Unsigned subtraction handles wrap. Reject first/reused/stale samples rather
   than presenting lifetime averages or a fabricated zero percent. */
static inline int task_cpu_sample(const struct ProcessUsage* before,const struct ProcessUsage* now,u32* permille) {
    if(before->pid!=now->pid||before->generation!=now->generation||
       !now->ticks_per_second||before->ticks_per_second!=now->ticks_per_second)return 0;
    u32 elapsed=now->scheduler_ticks-before->scheduler_ticks,cpu=now->cpu_ticks-before->cpu_ticks;
    if(!elapsed||elapsed>=0x80000000U||cpu>=elapsed*17ULL)return 0;
    /* Multiply/compare avoids 64-bit division helpers in freestanding apps. */
    u32 low=0,high=16000;
    while(low<high) {
        u32 mid=(low+high+1)/2;
        if((unsigned long long)cpu*1000 >= (unsigned long long)elapsed*mid)low=mid;
        else high=mid-1;
    }
    *permille=low;return 1;
}
static inline void task_cpu_text(char* out,u32 permille) {
    int i=0;
    if(permille>=10000)out[i++]=(char)('0'+permille/10000%10);
    if(permille>=1000)out[i++]=(char)('0'+permille/1000%10);
    if(permille>=100)out[i++]=(char)('0'+permille/100%10);
    out[i++]=(char)('0'+permille/10%10);out[i++]='.';
    out[i++]=(char)('0'+permille%10);out[i++]='%';out[i]=0;
}

static inline const char* task_space(const char* s) {
    while(*s==' '||*s=='\t')s++;
    return s;
}
static inline int task_word(const char** input,const char* word) {
    const char* s=task_space(*input);
    for(;*word;word++,s++) {
        char c=*s;if(c>='A'&&c<='Z')c+='a'-'A';
        if(c!=*word)return 0;
    }
    if(*s&&*s!=' '&&*s!='\t')return 0;
    *input=task_space(s);return 1;
}
static inline int task_parse_pid(const char* s,int* pid) {
    u32 value=0;s=task_space(s);
    if(*s<'0'||*s>'9')return 0;
    while(*s>='0'&&*s<='9') {
        u32 digit=(u32)(*s++-'0');
        if(value>(2147483647U-digit)/10U)return 0;
        value=value*10U+digit;
    }
    if(*task_space(s)||!value)return 0;
    *pid=(int)value;return 1;
}
static inline void task_number(char* out,usize value) {
    char digits[24];int n=0,i=0;
    do{digits[n++]=(char)('0'+value%10);value/=10;}while(value);
    while(n)out[i++]=digits[--n];
    out[i]=0;
}
static inline const char* task_state(int state) {
    if(state==PROC_STATE_RUNNING)return "RUNNING";
    if(state==PROC_STATE_READY)return "READY";
    if(state==PROC_STATE_EXITED)return "EXITED";
    return "UNKNOWN";
}
static inline const char* task_name(const char* path) {
    const char* name=path;
    for(;*path;path++)if(*path=='/')name=path+1;
    return name;
}
static inline int task_find(const struct KernelApi* api,int pid,struct ProcessInfo* out) {
    if(!api->proc_list)return 0;
    for(usize i=0;api->proc_list(i,out)>0;i++)if(out->pid==pid)return 1;
    return 0;
}
/* Return a stable explanation without guessing which kernel safeguard fired. */
static inline const char* task_terminate(const struct KernelApi* api,int pid) {
    struct ProcessInfo p;
    if(!api->proc_list||!api->proc_kill)return "Process APIs unavailable.";
    if(!task_find(api,pid,&p))return "PID not found (it may have exited).";
    if(api->proc_kill(pid)!=0)return "Refused: protected process, another user's process, or insufficient resources.";
    return "Termination requested for process and children.";
}
#endif
