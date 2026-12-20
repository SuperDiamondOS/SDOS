/* App crash reports (included by kernel_api.c).

   When a ring 3 app or thread is stopped by a CPU fault, the launcher prints a
   report to the app's own output (its capture, desktop console or the text
   terminal: whatever its stdout is). A GUI app with no terminal additionally
   gets a popup window (/SDOS/GUI/APPS/CRASH.BIN) showing the same raw text.

   The report names the faulting instruction as an offset into the app image
   or into the library that contains it, lists the registers, the raw top of
   the user stack and the stack words that point into code (likely return
   addresses), and points to /SDOS/SYMBOLS/<path>.SDSYM when the image was
   built with SYMBOLS=<path>:ON. SYMLOOK resolves the offsets to functions,
   source lines and variables. */
#define CRASH_APP_PATH "/SDOS/GUI/APPS/CRASH.BIN"
#define CRASH_REPORT_SIZE 3072U
struct CrashText {char* data;usize used,size;};
static void crash_put(struct CrashText* t,const char* s) {
    while(s&&*s&&t->used+1U<t->size)t->data[t->used++]=*s++;
    t->data[t->used]=0;
}
static void crash_hex(struct CrashText* t,usize value) {
    char text[2+sizeof(usize)*2+1];unsigned n=0;
    static const char digits[]="0123456789abcdef";
    char reversed[sizeof(usize)*2];
    do{reversed[n++]=digits[value&15U];value>>=4;}while(value&&n<sizeof(reversed));
    text[0]='0';text[1]='x';
    for(unsigned i=0;i<n;i++)text[2+i]=reversed[n-1-i];
    text[2+n]=0;crash_put(t,text);
}
static void crash_dec(struct CrashText* t,int value) {
    char text[12];unsigned n=0;unsigned v=value<0?0U-(unsigned)value:(unsigned)value;
    do{text[n++]=(char)('0'+v%10U);v/=10U;}while(v&&n<11U);
    if(value<0)crash_put(t,"-");
    while(n)
        {char c[2]={text[--n],0};crash_put(t,c);}
}
/* "app+0x12" / "/SDOS/LIBS/X.LIB+0x40" / 0 when the address is not code we know. */
static int crash_where(struct CrashText* t,usize address,const char* path,usize base,usize size,int relocatable) {
    if(address>=base&&address-base<size){
        crash_put(t,path);crash_put(t,"+");crash_hex(t,relocatable?address-base:address);return 1;
    }
    usize lib_base=0;const char* lib=kernel_api_lib_containing(address,&lib_base);
    if(lib){crash_put(t,lib);crash_put(t,"+");crash_hex(t,address-lib_base);return 1;}
    return 0;
}
static void crash_report(const char* path,int pid,int thread,const struct Ring3Fault* f,
                         usize base,usize size,int relocatable,int ring) {
    struct CrashText t={kernel_api_mem_alloc(CRASH_REPORT_SIZE),0,CRASH_REPORT_SIZE};
    if(!t.data){terminal_print("SDOS: app crashed (no memory for a report)\n");return;}
    t.data[0]=0;
    crash_put(&t,"\n*** ");crash_put(&t,path);crash_put(&t,thread?" (thread ":" (pid ");crash_dec(&t,pid);
    crash_put(&t,") crashed: ");crash_put(&t,ring3_fault_name(f->vector));crash_put(&t," ***\n");
    crash_put(&t,ring?"  ring 3 app: only this ":"  ring 0 app: only this ");
    crash_put(&t,thread?"thread was stopped\n":"app was stopped\n");
    crash_put(&t,"  ip ");crash_hex(&t,f->ip);
    if(f->vector==14) {
        crash_put(&t,"  address ");crash_hex(&t,f->address);
        crash_put(&t,(f->error&2U)?" (write":" (read");
        crash_put(&t,(f->error&1U)?", protection":", not present");
        if(f->error&16U)crash_put(&t,", instruction fetch");
        crash_put(&t,")");
    } else if(f->error){crash_put(&t,"  error ");crash_hex(&t,f->error);}
    crash_put(&t,"\n  in ");
    if(!crash_where(&t,f->ip,path,base,size,relocatable))crash_put(&t,"unknown code (not the app image or a library)");
    if(relocatable){crash_put(&t,"\n  image loaded at ");crash_hex(&t,base);}
    crash_put(&t,"\n  sp ");crash_hex(&t,f->sp);
    for(unsigned i=0;i<f->reg_count;i++) {
        crash_put(&t,i%4U?"  ":"\n  ");crash_put(&t,f->reg_names[i]);crash_put(&t,"=");crash_hex(&t,f->regs[i]);
    }
    crash_put(&t,"\n  return candidates:");
    unsigned shown=0;
    for(unsigned i=0;i<f->stack_count&&shown<10U;i++) {
        usize word=f->stack[i];
        if(!word)continue;
        usize lib_base;
        int known=(word>=base&&word-base<size)||kernel_api_lib_containing(word,&lib_base);
        if(!known)continue;
        crash_put(&t,shown%2U?"  ":"\n    ");crash_where(&t,word,path,base,size,relocatable);shown++;
    }
    if(!shown)crash_put(&t," none found");
    crash_put(&t,"\n  stack:");
    for(unsigned i=0;i<f->stack_count&&i<16U;i++){crash_put(&t,i%4U?" ":"\n    ");crash_hex(&t,f->stack[i]);}
    /* /SDOS/PROGRAMS/X.BIN -> /SDOS/SYMBOLS/PROGRAMS/X.BIN.SDSYM */
    char symbols[PROC_PATH_MAX+32]="/SDOS/SYMBOLS/";
    const char* sub=path[0]=='/'?path+1:path;
    if(sub[0]=='S'&&sub[1]=='D'&&sub[2]=='O'&&sub[3]=='S'&&sub[4]=='/')sub+=5;
    usize at=14;while(*sub&&at+7<sizeof(symbols))symbols[at++]=*sub++;
    const char* ext=".SDSYM";while(*ext)symbols[at++]=*ext++;
    symbols[at]=0;
    if(fat32_is_file(symbols)) {
        crash_put(&t,"\n  symbols: ");crash_put(&t,symbols);
        crash_put(&t,"\n  resolve: SYMLOOK ");crash_put(&t,symbols);crash_put(&t," ");
        crash_hex(&t,relocatable?f->ip-base:f->ip);
    } else {
        crash_put(&t,"\n  no symbols: ");crash_put(&t,symbols);crash_put(&t," (OS images: build with SYMBOLS=");crash_put(&t,path);crash_put(&t,":ON)");
    }
    crash_put(&t,"\n");
    kernel_api_print_impl(t.data);
    /* A GUI app has no terminal to show this in: open a popup with it.
       (Threads print into their process' console, so they count too.) */
    if(desktop_active()&&!capture_at(task_current())&&!desktop_write(0)) {
        if(t.used>=PROC_ARGS_MAX)t.data[PROC_ARGS_MAX-1]=0;
        (void)kernel_api_proc_spawn(CRASH_APP_PATH,t.data,1);
    }
    kernel_api_mem_free(t.data);
}
