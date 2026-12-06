#include "user_api.h"

extern void error_inject(unsigned vector, usize code);
static int number(const char** text, usize* value) {
    const char* p=*text; unsigned base=10, digits=0; usize n=0;
    while(*p==' ')p++;
    if(p[0]=='0'&&(p[1]=='x'||p[1]=='X')){base=16;p+=2;}
    for(;;p++) {
        unsigned d=*p>='0'&&*p<='9'?*p-'0':*p>='a'&&*p<='f'?*p-'a'+10:
                   *p>='A'&&*p<='F'?*p-'A'+10:99;
        if(d>=base)break;
        if(n>((usize)-1-d)/base)return 0;
        n=n*base+d;digits++;
    }
    if(!digits||(*p&&*p!=' '))return 0;
    *value=n;*text=p;return 1;
}
static int eq(const char* a,const char* b) {
    while(*a&&*a==*b){a++;b++;}return *a==*b;
}
void app_main(const struct KernelApi* api) {
    const char* p=api->get_command_line();usize vector=0,code=0;int real=0;
    if(!p)p="";
    while(*p==' ')p++;
    if(eq(p,"DE")||eq(p,"de")){real=1;vector=0;}
    else if(eq(p,"UD")||eq(p,"ud")){real=1;vector=6;}
    else if(eq(p,"GP")||eq(p,"gp")){real=1;vector=13;}
    else if(eq(p,"PF")||eq(p,"pf")){real=1;vector=14;}
    else {
        if(!number(&p,&vector)||vector>31)goto help;
        while(*p==' ')p++;
        if(*p&&!number(&p,&code))goto help;
        while(*p==' ')p++;
        if(*p)goto help;
        unsigned mask=(1U<<8)|(1U<<10)|(1U<<11)|(1U<<12)|(1U<<13)|(1U<<14)|(1U<<17)|(1U<<21)|(1U<<29)|(1U<<30);
#ifndef SDOS_X86_64
        /* Match the legacy boot IDT's normalized #CP/#VC stubs. */
        mask&=~((1U<<21)|(1U<<29));
#endif
        if(code&&!(mask&(1U<<vector))) {
            api->print("This vector has no CPU error-code slot. Omit the code.\n");return;
        }
    }
    api->print(real?"ERROR: genuine CPU fault. SDOS WILL HALT; unsaved work may be lost.\n":
                    "ERROR: synthetic exception frame (not a hardware failure). SDOS WILL HALT.\n");
    api->print("Press Y to trigger; any other key cancels.\n");
    char answer=api->read_char();if(answer!='y'&&answer!='Y')return;
    if(!real){error_inject((unsigned)vector,code);return;}
    if(vector==0)__asm__ volatile("xor %%edx,%%edx; mov $1,%%eax; xor %%ecx,%%ecx; div %%ecx":::"eax","ecx","edx","cc");
    if(vector==6)__asm__ volatile("ud2");
    if(vector==13)__asm__ volatile("mov $0xffff,%%ax; mov %%ax,%%ds":::"eax");
    if(vector==14) {
#ifdef SDOS_X86_64
        (void)*(volatile u8*)(usize)0x200000000UL;
#else
        (void)*(volatile u8*)(usize)0x0013f000U;
#endif
    }
    api->print("ERROR: requested fault did not occur on this memory map.\n");return;
help:
    api->print("ERROR DE|UD|GP|PF     generate a real CPU exception\n"
               "ERROR vector [code]  synthetic exception 0..31 (decimal or 0xHEX)\n"
               "Example: ERROR 0x0E 2\n"
               "Synthetic CR2 is unchanged; reserved vectors are diagnostics only.\n"
               "Not IRQ injection. This tests the panic screen and halts the OS.\n");
}
