#include "user_api.h"
struct Shared {volatile u32 count[2],stop,done[2],errors;};
static const char* path="/SDOS/TERM/TEST/PREEMPT.BIN";
static void args(char* out,usize address,int slot) {
    static const char hex[]="0123456789abcdef";
    *out++='W';*out++=(char)('0'+slot);*out++=' ';
    for(int i=(int)sizeof(usize)*2-1;i>=0;i--)*out++=hex[(address>>(i*4))&15];
    *out=0;
}
void app_main(const struct KernelApi* api) {
    const char* cmd=api->get_command_line();
    if(cmd && cmd[0]=='W' && (cmd[1]=='0'||cmd[1]=='1') && cmd[2]==' ') {
        usize address=0;int slot=cmd[1]-'0';
        for(const char* p=cmd+3;*p;p++) {
            unsigned n=*p>='0'&&*p<='9'?(unsigned)(*p-'0'):(unsigned)(*p-'a'+10);
            if(n>15)return;address=(address<<4)|n;
        }
        struct Shared* shared=(struct Shared*)address;
        u32 expected=0x13579000U+(u32)slot,observed;
#ifdef SDOS_ARM32
        register u32 sentinel __asm__("r8")=expected;
        __asm__ volatile("":"+r"(sentinel));
#else
        __asm__ volatile("movd %0,%%xmm7"::"r"(expected));
#endif
        /* Intentionally no kernel API calls and no yield in this loop. */
        while(!shared->stop)shared->count[slot]++;
#ifdef SDOS_ARM32
        __asm__ volatile("":"+r"(sentinel));observed=sentinel;
#else
        __asm__ volatile("movd %%xmm7,%0":"=r"(observed));
#endif
        if(observed!=expected)shared->errors++;
        shared->done[slot]=1;
        return;
    }
    struct Shared* shared=api->mem_alloc(sizeof(*shared));
    if(!shared){api->print("PREEMPT FAIL: allocation\n");return;}
    *shared=(struct Shared){0};char command[4+sizeof(usize)*2];
    args(command,(usize)shared,0);int a=api->proc_spawn(path,command,1);
    args(command,(usize)shared,1);int b=api->proc_spawn(path,command,1);
    if(a<=0||b<=0){shared->stop=1;api->print("PREEMPT FAIL: spawn\n");return;}
    for(volatile u32 spin=0;spin<200000000U;spin++)
        if(shared->count[0]>=25000U && shared->count[1]>=25000U)break;
    int passed=shared->count[0]>=25000U && shared->count[1]>=25000U;
    shared->stop=1;
    while(!shared->done[0] || !shared->done[1])api->yield();
    passed=passed && !shared->errors;
    /* Reap before releasing storage still reachable from a worker's stack. */
    for(;;) {
        struct ProcessInfo p;int live=0;
        for(usize i=0;api->proc_list(i,&p);i++)if(p.pid==a||p.pid==b)live=1;
        if(!live)break;api->yield();
    }
    api->mem_free(shared);
    api->print(passed?"PREEMPT PASS: two non-yielding workers; register state preserved.\n":
                      "PREEMPT FAIL: workers starved or register state corrupted.\n");
}
