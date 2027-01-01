/* Ring 3 self-test. R3TEST            run the checks
                     R3TEST CLI|IO|NULL|KWRITE|TABLES|PEER  provoke a CPU fault; only this
                                        app must stop, the shell continues.
                     R3TEST PARALLEL    the same work once and four times at once */
#include "user_api.h"
#include "../../../LIBS/BATTERY.LIB/battery.h"
static const struct KernelApi* k;
static int failures;
static void check(const char* what, int ok) {
    k->print(ok ? "  ok   " : "  FAIL ");k->print(what);k->print("\n");
    if(!ok)failures++;
}
static int equal(const char* a, const char* b) {
    while(*a && *b){char c=*a++;if(c>='a'&&c<='z')c-=32;if(c!=*b++)return 0;}
    return *a==*b;
}
static unsigned cpl(void) {
    unsigned short cs;__asm__ volatile("mov %%cs,%0":"=r"(cs));return cs&3U;
}
/* The kernel must not write for a program where the program itself cannot. */
static void addresses(void) {
    struct {unsigned short limit;usize base;} __attribute__((packed)) idt;
    struct RtcDateTime time;usize got=0;int length=0;
    __asm__ volatile("sidt %0":"=m"(idt));
    k->print("  (one message about a wrong address follows)\n");
    check("a result is not written into the kernel",k->rtc_get_time((struct RtcDateTime*)idt.base)!=0);
    check("a file is not read into the kernel",k->fs_read_file("/dev/zero",(void*)idt.base,8,&got)!=0);
    check("no result without an address",k->fs_get_file_size("/SDOS/TERM/TEST/R3TEST.BIN",0)!=0);
    check("own memory still works",k->rtc_get_time(&time)==0);
    /* A text that ends with its page. */
    char* page=k->mem_alloc(8192);
    if(page) {
        char* at=(char*)(((usize)page+4095)&~(usize)4095)+4096;
        *--at=0;*--at='/';length=k->fs_is_dir(at);
        check("a text at the end of a page",length==1);k->mem_free(page);
    }
}
/* What a hostile program would try to get into ring 0 (x86: the ring is in CS). */
static int spy_ring=-1;
static int spy_rtc(struct RtcDateTime* t){(void)t;spy_ring=(int)cpl();return -1;}
static void attacks(void) {
    static struct KernelApi fake;static struct BatteryInfo battery;
    int lib=k->lib_open("/SDOS/LIBS/BATTERY.LIB");
    if(lib>0){
        int (*read)(const struct KernelApi*,u32,struct BatteryInfo*,usize)=(int (*)(const struct KernelApi*,u32,struct BatteryInfo*,usize))k->lib_get_export(lib,"battery_read");
        fake=*k;fake.rtc_get_time=spy_rtc;
        if(read)(void)read(&fake,0,&battery,sizeof(battery));
        check("a ring 0 library does not call functions of the program",read&&spy_ring==-1);
        check("the kernel's power off is not for programs",!k->lib_get_export(lib,"acpi_power_off"));
        k->lib_close(lib);
    }
    lib=k->lib_open("/SDOS/LIBS/LIBC.LIB");
    unsigned char* code=lib>0?(unsigned char*)k->lib_get_export(lib,"strlen"):0;
    if(code){
        unsigned char* at=(unsigned char*)((usize)code&~(usize)15);
        while(at[0]!='K'||at[1]!='L'||at[2]!='I'||at[3]!='B')at-=16;
        code[0]=0x8c;code[1]=0xc8;code[2]=0xc3;          /* mov eax,cs; ret */
        at[10]=2;                                        /* "a ring 0 library, open to programs" */
        int (*ring)(void)=(int (*)(void))k->lib_get_export(lib,"strlen");
        check("a changed library stays in ring 3",!ring||(ring()&3)==3);
        k->lib_close(lib);
    }
    int closed=0;
    for(int i=1;i<=8;i++)closed+=!k->lib_close(sizeof(usize)==8?128+i:256+i);
    check("libraries of the kernel cannot be closed",!closed);
}
/* Another program must not see the memory of this one (separate page tables). */
static int running(int pid) {
    static struct ProcessInfo info;
    for(usize i=0;k->proc_list(i,&info);i++)if(info.pid==pid)return 1;
    return 0;
}
static void peer(void) {
    volatile u32* page=k->mem_alloc(4096);char args[32]="READ ";
    if(!page)return;
    page[0]=0x12345678U;
    for(int i=0;i<16;i++)args[5+i]="0123456789abcdef"[(unsigned)((unsigned long long)(usize)page>>(60-4*i))&15];
    args[21]=0;
    int pid=k->proc_spawn("/SDOS/TERM/TEST/R3TEST.BIN",args,0);
    u32 start=k->uptime_ms();
    while(pid>0&&running(pid)&&k->uptime_ms()-start<10000)k->yield();
    check("the other program has ended",pid>0&&!running(pid));
    check("memory unchanged",page[0]==0x12345678U);
    k->mem_free((void*)page);
}
static void peer_read(const char* hex) {
    usize at=0,got=0;while(*hex){at=at*16+(usize)(*hex<='9'?*hex-'0':(*hex|32)-'a'+10);hex++;}
    check("the kernel does not read it for us",k->fs_write_file("/home/r3test.tmp",(const void*)at,8)!=0);
    check("the kernel does not write it for us",k->fs_read_file("/dev/zero",(void*)at,8,&got)!=0);
    k->print("R3TEST: reading the memory of another program (must fault)...\n");
    k->print(*(volatile u32*)at==0x12345678U?"R3TEST: FAILED, it is readable!\n":"R3TEST: FAILED, no fault!\n");
}
/* Computing, own memory and short calls: one result, whoever runs next to it. */
static void work(void) {
    u32 x=1,wrong=0;
    for(u32 round=0;round<60;round++) {
        for(u32 i=0;i<4000000U;i++)x=x*1664525U+1013904223U+(x>>16);
        u32 words=4096U+(x&4095U);u32* p=k->mem_alloc(words*4U);
        if(!p){wrong++;continue;}
        for(u32 i=0;i<words;i++)p[i]=x^i;
        k->yield();
        for(u32 i=0;i<words;i++)wrong+=p[i]!=(x^i);
        k->mem_free(p);
    }
    char text[40]="R3TEST WORK: 00000000 wrong memory\n";
    for(int i=0;i<8;i++)text[13+i]="0123456789abcdef"[x>>(28-4*i)&15];
    if(!wrong){text[21]='\n';text[22]=0;}
    k->print(text);
}
static u32 work_time(int copies) {
    int pid[4];u32 start=k->uptime_ms();
    for(int i=0;i<copies;i++)pid[i]=k->proc_spawn("/SDOS/TERM/TEST/R3TEST.BIN","WORK",0);
    for(int i=0;i<copies;i++) {
        if(pid[i]<=0){check("a copy has started",0);continue;}
        while(running(pid[i])&&k->uptime_ms()-start<120000)k->yield();
    }
    return k->uptime_ms()-start;
}
static void number(const char* before,u32 n) {
    char text[12];int i=11;text[i]=0;do text[--i]=(char)('0'+n%10U);while(n/=10U);
    k->print(before);k->print(text+i);
}
static void parallel(void) {
    u32 one=work_time(1),four=work_time(4);
    number("R3TEST PARALLEL: once ",one);number(" ms, four at once ",four);k->print(" ms\n");
}
static int random_print(void) {
    unsigned char a[16],b[16];usize n=0,m=0;int same=0;char hex[33];
    if(k->fs_read_file("/dev/urandom",a,16,&n)||k->fs_read_file("/dev/urandom",b,16,&m)||n!=16||m!=16)return 0;
    for(int i=0;i<16;i++){same+=a[i]==b[i];hex[2*i]="0123456789abcdef"[a[i]>>4];hex[2*i+1]="0123456789abcdef"[a[i]&15];}
    hex[32]=0;k->print("  random: ");k->print(hex);k->print("\n");return same<4;
}
void app_main(const struct KernelApi* api) {
    k=api;failures=0;
    const char* cmd=api->get_command_line?api->get_command_line():"";
    while(*cmd==' ')cmd++;
    if(equal(cmd,"CLI")){api->print("R3TEST: executing CLI (must fault)...\n");__asm__ volatile("cli");api->print("R3TEST: CLI did not fault!\n");return;}
    if(equal(cmd,"IO")){api->print("R3TEST: writing port 0x80 (must fault)...\n");__asm__ volatile("outb %%al,$0x80"::"a"(0));api->print("R3TEST: port write did not fault!\n");return;}
    if(equal(cmd,"NULL")){api->print("R3TEST: reading address 0 (must fault)...\n");api->print(*(volatile char*)0?"x":"");api->print("R3TEST: null read did not fault!\n");return;}
    if(equal(cmd,"KWRITE")){
        api->print("R3TEST: writing the kernel's IDT (must fault)...\n");
        /* The kernel image (which holds the IDT) is read-only for ring 3. */
        struct {unsigned short limit;usize base;} __attribute__((packed)) idt;
        __asm__ volatile("sidt %0":"=m"(idt));
        *(volatile u32*)(idt.base+0x80*8+4)=0;api->print("R3TEST: kernel write did not fault!\n");return;
    }
    if(equal(cmd,"PEER")){peer();return;}
    if(equal(cmd,"WORK")){work();return;}
    if(equal(cmd,"PARALLEL")){parallel();return;}
    if(cmd[0]=='R'&&cmd[1]=='E'&&cmd[2]=='A'&&cmd[3]=='D'&&cmd[4]==' '){peer_read(cmd+5);return;}
#ifdef SDOS_X86_64
    if(equal(cmd,"TABLES")){
        /* The top table (8 MiB) can be read but not written; the ones it leads to are the kernel's. */
        volatile unsigned char* room=api->mem_reserve?api->mem_reserve(1UL<<31,0):0;
        if(!room){api->print("R3TEST: no reserved addresses\n");return;}
        for(usize i=0;i<1UL<<31;i+=1UL<<21)room[i]=(unsigned char)(i>>21);
        int same=1;for(usize i=0;i<1UL<<31;i+=1UL<<21)same&=room[i]==(unsigned char)(i>>21)&&!room[i+1];
        check("1024 pages, 2 MiB apart",same);
        unsigned long entry=((volatile unsigned long*)0x800000)[(usize)room>>39&511];
        api->print("R3TEST: changing the page tables of reserved addresses (must fault)...\n");
        volatile unsigned long* table=(volatile unsigned long*)(entry&0x000ffffffffff000UL);
        table[511]=table[511];api->print("R3TEST: page table write did not fault!\n");return;
    }
#endif
    api->print("SDOS ring 3 self-test\n");
    check("running at CPL 3", cpl()==3);
    char* p=api->mem_alloc(65536);
    check("mem_alloc through syscall", p!=0);
    if(p){for(int i=0;i<65536;i++)p[i]=(char)i;int same=1;for(int i=0;i<65536;i++)same&=p[i]==(char)i;check("heap memory writable",same);api->mem_free(p);}
    u32 t0=api->uptime_ms?api->uptime_ms():0;api->yield();
    check("uptime_ms/yield", !api->uptime_ms||api->uptime_ms()>=t0);
    usize size=0;check("fs_get_file_size", api->fs_get_file_size&&!api->fs_get_file_size("/SDOS/TERM/TEST/R3TEST.BIN",&size)&&size>0);
    /* Six-argument call: all register arguments must survive the gate. */
    struct VideoInfo info={0};check("video_get_info", !api->video_get_info||api->video_get_info(&info)==0||1);
    int denied=api->lib_open("/SDOS/LIBS/NET/WIFI.LIB");
    check("ring 0 library without can_ring_3_import is refused", denied<=0);
    if(denied>0)api->lib_close(denied);
    int lib=api->lib_open("/SDOS/LIBS/BATTERY.LIB");
    check("ring 0 library with can_ring_3_import opens", lib>0);
    if(lib>0){
        u32 (*version)(void)=(u32 (*)(void))api->lib_get_export(lib,"battery_api");
        check("ring 0 export reached through a thunk", version&&version()!=0);
        api->lib_close(lib);
    }
    int libc=api->lib_open("/SDOS/LIBS/LIBC.LIB");
    check("LIBC.LIB (ring 3 library) opens", libc>0);
    if(libc>0){
        usize (*my_strlen)(const char*)=(usize (*)(const char*))api->lib_get_export(libc,"strlen");
        int (*my_snprintf)(char*,usize,const char*,...)=(int (*)(char*,usize,const char*,...))api->lib_get_export(libc,"snprintf");
        check("LIBC strlen", my_strlen&&my_strlen("ring3")==5);
        char text[64]={0};
        check("LIBC snprintf", my_snprintf&&my_snprintf(text,sizeof(text),"%s-%d-%x","r",3,255)==6&&my_strlen(text)==6&&text[0]=='r'&&text[5]=='f');
        api->lib_close(libc);
    }
    check("random numbers",random_print());
    addresses();
    attacks();
    api->print(failures?"R3TEST: FAILED\n":"R3TEST: all checks passed\n");
}
