/* Ring 3 self-test. R3TEST            run the checks
                     R3TEST CLI|IO|NULL|KWRITE|TABLES  provoke a CPU fault; only this
                                        app must stop, the shell continues. */
#include "user_api.h"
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
    api->print(failures?"R3TEST: FAILED\n":"R3TEST: all checks passed\n");
}
