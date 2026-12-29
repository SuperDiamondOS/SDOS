/* Remote debugging client. Raw TCP, one connection, text framing.

   Device -> server, each message a header line, then (for some) a payload:
     HELLO SDOS-RDBG 1 <arch>\n
     OUT <n>\n<n bytes of console text>
     MSG <text>\n
     TXT <n>\n<n bytes: the 80x25 text screen, one line per row>
     SHOT <width> <height> <rshift> <gshift> <bshift> <n>\n<n bytes: 32bpp rows>
     SHOT8 <width> <height> <n>\n<768 bytes RGB palette, then width*height indices>
       (SHOT8 while a graphics canvas is presented, SHOT for the text console)
     MEM <hex address> <n>\n<n bytes>
     ERR <text>\n
   Server -> device, one command per line:
     PING                    -> MSG PONG
     KEYS <text>             type keys; escapes \n \r \t \b \e \\ \xHH
     SCAN <hex bytes>        raw keyboard bytes (set 1), for games: 1f = S down, 9f = S up
     MOUSE <x> <y> <buttons> pointer to a place on the screen; buttons 1 left 2 right 4 middle
     MOVE <dx> <dy> <buttons>  moves it, also while a game holds the pointer
     SCREEN                  -> TXT (text console cells)
     SHOT                    -> SHOT (linear framebuffer)
     PEEK <hex addr> <len>   -> MEM (len <= 65536; bad addresses fault!)
     INFO                    -> MSG uptime, pictures shown by windows, screen updates
     REBOOT                  reboots the machine
     SEMIREBOOT              restarts SDOS without a hardware reset
   If HOST does not resolve, the client broadcasts "SDOS_RDBG?" on UDP to
   the same port; the server replies "SDOS_RDBG <ipv4>". */
#include "remote_dbg.h"
#include "../kernel_api/kernel_api.h"
#include "../desktop/desktop.h"
#include "desktop_api.h"
#include "../textdisp/textdisp.h"
#include "../monitors/monitors.h"
#include "../terminal/terminal.h"
extern const struct KernelApi* kernel_api_user_table(void);
extern int kernel_api_video_snapshot(const u8** pixels,int* stride,int* width,int* height) __attribute__((weak));
#include "../../../files/SDOS/LIBS/NET/TCP.LIB/transport.h"

static struct RemoteDbg* dbg;
static void push_key(char c){if(dbg->key_head-dbg->key_tail<sizeof(dbg->keys))dbg->keys[dbg->key_head++%sizeof(dbg->keys)]=c;}

/* ---- helpers -------------------------------------------------------- */
static const struct KernelApi* api;
static u32 handle;
static usize length(const char* s){usize n=0;while(s[n])n++;return n;}
static void append(char* out,usize cap,const char* s){usize n=length(out);while(*s&&n+1<cap)out[n++]=*s++;out[n]=0;}
static void append_u(char* out,usize cap,u32 v,int base){
    char t[12];int n=0;do{u32 d=v%(u32)base;t[n++]=(char)(d<10?'0'+d:'a'+d-10);v/=(u32)base;}while(v);
    char r[13];int i=0;while(n)r[i++]=t[--n];r[i]=0;append(out,cap,r);
}
static void sleep_ms(u32 ms){u32 start=api->uptime_ms();while(api->uptime_ms()-start<ms)(void)api->thread_wait(0,0,20);}
static int send_raw(const void* data,usize n){
    const u8* p=data;
    while(n){usize chunk=n>65536?65536:n;
        struct NetTransportRequest r={NET_TRANSPORT_VERSION,handle,0,0,{0},(void*)p,chunk,0,10000};
        if(api->net_transport(NET_TCP_SEND,&r,sizeof(r)))return -1;
        p+=chunk;n-=chunk;}
    return 0;
}
static int send_line(const char* s){return send_raw(s,length(s));}
static int send_block(const char* head,const void* data,usize n){
    char line[96];line[0]=0;append(line,sizeof(line),head);append(line,sizeof(line)," ");
    append_u(line,sizeof(line),(u32)n,10);append(line,sizeof(line),"\n");
    return send_line(line)||send_raw(data,n);
}
static int hexval(char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;}
static usize parse_hex(const char** s){usize v=0;while(**s==' ')++*s;if((*s)[0]=='0'&&((*s)[1]=='x'||(*s)[1]=='X'))*s+=2;
    int d;while((d=hexval(**s))>=0){v=v*16+(usize)d;++*s;}return v;}
static usize parse_dec(const char** s){usize v=0;while(**s==' ')++*s;while(**s>='0'&&**s<='9'){v=v*10+(usize)(**s-'0');++*s;}return v;}
static int starts(const char* s,const char* p){while(*p)if(*s++!=*p++)return 0;return *s==0||*s==' ';}

/* ---- commands ------------------------------------------------------- */
static int cmd_screen(void){
    struct TextDisplayFrame f;terminal_text_frame(&f,0);
    static char text[81*50];usize n=0;
    u32 rows=f.rows>50?50:f.rows,cols=f.columns>80?80:f.columns;
    for(u32 y=0;y<rows;y++){for(u32 x=0;x<cols;x++){char c=(char)(f.cells[y*f.columns+x]&255);text[n++]=(u8)c>=32&&(u8)c<127?c:' ';}text[n++]='\n';}
    return send_block("TXT",text,n);
}
/* In large pieces: each send waits until the other side has acknowledged it, for one row up to 50 ms. */
static int send_rows(const u8* rows,usize row,usize stride,usize count){
    if(row==stride)return send_raw(rows,row*count);
    usize fit=65536/row;u8* block=fit>1?api->mem_alloc(fit*row):0;int bad=0;
    for(usize y=0;y<count&&!bad;){
        usize n=block?(count-y<fit?count-y:fit):1;
        if(block)for(usize i=0;i<n;i++)for(usize j=0;j<row;j++)block[i*row+j]=rows[(y+i)*stride+j];
        bad=send_raw(block?block:rows+y*stride,n*row);y+=n;
    }
    if(block)api->mem_free(block);
    return bad;
}
static int cmd_shot(void){
    /* Graphics mode: the last 8-bit canvas presented to the monitors. */
    const u8* pixels=0;int stride=0,w=0,h=0;   /* monitors_extent only raises w and h */
    int have=!monitors_last_frame(&pixels,&stride,&w,&h)||
             (kernel_api_video_snapshot&&!kernel_api_video_snapshot(&pixels,&stride,&w,&h));
    if(have&&w>0&&h>0&&stride>=w){
        static u8 palette[768];monitors_current_palette(palette);
        char line[96];line[0]=0;append(line,sizeof(line),"SHOT8 ");
        append_u(line,sizeof(line),(u32)w,10);append(line,sizeof(line)," ");append_u(line,sizeof(line),(u32)h,10);
        append(line,sizeof(line)," ");append_u(line,sizeof(line),768U+(u32)(w*h),10);append(line,sizeof(line),"\n");
        if(send_line(line)||send_raw(palette,768))return -1;
        return send_rows(pixels,(usize)w,(usize)stride,(usize)h);
    }
    /* Text console drawn into the boot framebuffer (32 bpp). */
    struct TextDisplayFrame f;terminal_text_frame(&f,0);
    if(!f.framebuffer||!f.width||!f.height||f.pitch<f.width*4)return send_line("ERR no framebuffer (VGA text mode: use SCREEN)\n");
    char line[128];line[0]=0;append(line,sizeof(line),"SHOT ");
    append_u(line,sizeof(line),f.width,10);append(line,sizeof(line)," ");append_u(line,sizeof(line),f.height,10);
    u32 shifts[3]={f.red_shift,f.green_shift,f.blue_shift};
    for(int i=0;i<3;i++){append(line,sizeof(line)," ");append_u(line,sizeof(line),shifts[i],10);}
    append(line,sizeof(line)," ");append_u(line,sizeof(line),f.width*f.height*4,10);append(line,sizeof(line),"\n");
    if(send_line(line))return -1;
    return send_rows((const u8*)f.framebuffer,(usize)f.width*4,f.pitch,f.height);
}
/* Copies memory whose page has RAM (or a device) behind it; what a program frees meanwhile
   must not end the debugger with a page fault. n stays inside one page. */
static int peek_page(u8* out,usize address,usize n){
#if defined(SDOS_X86_64)
    usize flags,entry;int there=!(address>>47);
    __asm__ volatile("pushfq; pop %0; cli; mov %%cr3,%1":"=r"(flags),"=r"(entry)::"memory");
    for(int shift=39;there&&shift>=12;shift-=9){
        entry=((const volatile usize*)(entry&0x000ffffffffff000UL))[(address>>shift)&511U];
        there=(int)(entry&1U);
        if(shift>12&&shift<39&&(entry&128U))break;
    }
    if(there)for(usize i=0;i<n;i++)out[i]=((const volatile u8*)address)[i];
    __asm__ volatile("push %0; popfq"::"r"(flags):"memory","cc");
    return there?0:-1;
#else
    for(usize i=0;i<n;i++)out[i]=((const volatile u8*)address)[i];
    return 0;
#endif
}
static int cmd_peek(const char* args){
    static u8 page[4096];
    usize address=parse_hex(&args),n=parse_dec(&args);
    if(!n||n>65536)return send_line("ERR PEEK <hex address> <1..65536>\n");
    for(usize at=address&~(usize)4095;at<address+n;at+=4096)if(peek_page(page,at<address?address:at,1))return send_line("ERR no memory at this address\n");
    char line[96];line[0]=0;append(line,sizeof(line),"MEM ");
    char hex[20];hex[0]=0;
    for(int shift=(int)sizeof(usize)*8-4;shift>=0;shift-=4){char d[2]={"0123456789abcdef"[(address>>shift)&15],0};append(hex,sizeof(hex),d);}
    append(line,sizeof(line),hex);append(line,sizeof(line)," ");append_u(line,sizeof(line),(u32)n,10);append(line,sizeof(line),"\n");
    if(send_line(line))return -1;
    while(n){
        usize part=4096-(address&4095);if(part>n)part=n;
        if(peek_page(page,address,part))for(usize i=0;i<part;i++)page[i]=0;   /* gone since the check */
        if(send_raw(page,part))return -1;
        address+=part;n-=part;
    }
    return 0;
}
static void cmd_keys(const char* s){
    while(*s){char c=*s++;
        if(c=='\\'&&*s){char e=*s++;
            if(e=='n')c='\n';else if(e=='r')c='\r';else if(e=='t')c='\t';else if(e=='b')c=8;else if(e=='e')c=27;
            else if(e=='x'&&hexval(s[0])>=0&&hexval(s[1])>=0){c=(char)(hexval(s[0])*16+hexval(s[1]));s+=2;}
            else c=e;}
        push_key(c);}
}
static void cmd_scan(const char* s){
    for(;;){while(*s==' ')s++;
        if(hexval(*s)<0)return;
        u8 v=(u8)parse_hex(&s);
        if(dbg->scan_head-dbg->scan_tail<sizeof(dbg->scans)){dbg->scans[dbg->scan_head%sizeof(dbg->scans)]=v;dbg->scan_head++;}}
}
static int signed_number(const char** s){while(**s==' ')++*s;int minus=**s=='-';if(minus)++*s;int v=(int)parse_dec(s);return minus?-v:v;}
static void cmd_mouse(const char* s,int absolute){
    int x=signed_number(&s),y=signed_number(&s),b=signed_number(&s);
    if(dbg->mouse_head-dbg->mouse_tail>=64U)return;
    dbg->mouse[dbg->mouse_head%64U]=(struct RemoteMouse){absolute,x,y,(u8)(b&7)};dbg->mouse_head++;
}
static int command(const char* line){
    if(starts(line,"SCAN")){cmd_scan(line+4);return 0;}
    if(starts(line,"MOUSE")){cmd_mouse(line+5,1);return 0;}
    if(starts(line,"MOVE")){cmd_mouse(line+4,0);return 0;}
    if(starts(line,"PING"))return send_line("MSG PONG\n");
    if(starts(line,"KEYS")){cmd_keys(line[4]?line+5:line+4);return 0;}
    if(starts(line,"SCREEN"))return cmd_screen();
    if(starts(line,"SHOT"))return cmd_shot();
    if(starts(line,"PEEK"))return cmd_peek(line+4);
    if(starts(line,"INFO")){char m[128]="MSG uptime_ms=";append_u(m,sizeof(m),api->uptime_ms(),10);
        append(m,sizeof(m)," console_bytes=");append_u(m,sizeof(m),dbg->ring_head,10);
        u32 counters[10];
        if(api->desktop_control&&!api->desktop_control(DESK_COUNTERS,counters,sizeof(counters))){
            append(m,sizeof(m)," pictures=");append_u(m,sizeof(m),counters[2],10);append(m,sizeof(m)," updates=");append_u(m,sizeof(m),counters[3],10);}
        append(m,sizeof(m),"\n");return send_line(m);}
    if(starts(line,"REBOOT")){send_line("MSG rebooting\n");sleep_ms(200);if(api->power_reboot)api->power_reboot();return 0;}
    if(starts(line,"SEMIREBOOT")){send_line("MSG restarting\n");sleep_ms(200);
        return api->power_semireboot&&!api->power_semireboot(0)?0:send_line("ERR restart refused; see the console\n");}
    return send_line("ERR unknown command\n");
}

/* ---- connection ----------------------------------------------------- */
static int discover(char out[16]){
    struct NetTransportRequest r={NET_TRANSPORT_VERSION,0,0,0,{0},0,0,0,0};
    if(api->net_transport(NET_UDP_OPEN,&r,sizeof(r)))return -1;
    u32 udp=r.handle;int found=-1;
    static const char probe[]="SDOS_RDBG?";
    struct NetTransportRequest s={NET_TRANSPORT_VERSION,udp,0,dbg->port,{255,255,255,255},(void*)probe,sizeof(probe)-1,0,0};
    if(!api->net_transport(NET_UDP_SEND,&s,sizeof(s))){
        char reply[64];
        struct NetTransportRequest q={NET_TRANSPORT_VERSION,udp,0,0,{0},reply,sizeof(reply)-1,0,1500};
        if(!api->net_transport(NET_UDP_RECV,&q,sizeof(q))&&q.transferred>10){
            reply[q.transferred]=0;
            if(starts(reply,"SDOS_RDBG")){
                /* Use the sender's address: the reply text is informational. */
                out[0]=0;for(int i=0;i<4;i++){append_u(out,16,q.address[i],10);if(i<3)append(out,16,".");}
                found=0;
            }
        }
    }
    struct NetTransportRequest c={NET_TRANSPORT_VERSION,udp,0,0,{0},0,0,0,0};
    api->net_transport(NET_UDP_CLOSE,&c,sizeof(c));
    return found;
}
static int connect_to(const char* target){
    struct NetTransportRequest r={NET_TRANSPORT_VERSION,0,target,dbg->port,{0},0,0,0,5000};
    if(api->net_transport(NET_TCP_OPEN,&r,sizeof(r)))return -1;
    handle=r.handle;return 0;
}
static void close_connection(void){
    struct NetTransportRequest r={NET_TRANSPORT_VERSION,handle,0,0,{0},0,0,0,0};
    api->net_transport(NET_TCP_CLOSE,&r,sizeof(r));handle=0;
}
static void session(void){
    #if defined(SDOS_X86_64)
    const char* arch="x86_64";
    #elif defined(SDOS_ARM32)
    const char* arch="arm32";
    #else
    const char* arch="i686";
    #endif
    char hello[64]="HELLO SDOS-RDBG 1 ";append(hello,sizeof(hello),arch);append(hello,sizeof(hello),"\n");
    if(send_line(hello))return;
    u32 sent=dbg->ring_head>RDBG_RING_SIZE?dbg->ring_head-RDBG_RING_SIZE:0;   /* whole backlog */
    static char line[1024];usize used=0;u32 told=api->uptime_ms();
    for(;;){
        while(sent!=dbg->ring_head){
            u32 head=dbg->ring_head,n=head-sent;
            if(n>RDBG_RING_SIZE){sent=head-RDBG_RING_SIZE;n=RDBG_RING_SIZE;}
            u32 at=sent%RDBG_RING_SIZE;if(n>RDBG_RING_SIZE-at)n=RDBG_RING_SIZE-at;if(n>4096)n=4096;
            if(send_block("OUT",dbg->ring+at,n))return;told=api->uptime_ms();
            sent+=n;
        }
        /* A server whose computer froze or lost its power never says that it is gone, and an idle
           device would wait for it for ever. An empty OUT now and then finds out. */
        if(api->uptime_ms()-told>=10000U){if(send_line("OUT 0\n"))return;told=api->uptime_ms();}
        char in[512];
        struct NetTransportRequest r={NET_TRANSPORT_VERSION,handle,0,0,{0},in,sizeof(in),0,0};
        int rc=api->net_transport(NET_TCP_RECV,&r,sizeof(r));
        if(rc==1||rc<0)return;                  /* EOF or error */
        if(rc==0)for(usize i=0;i<r.transferred;i++){
            char c=in[i];
            if(c=='\n'){line[used]=0;if(used&&line[used-1]=='\r')line[used-1]=0;used=0;if(command(line))return;}
            else if(used+1<sizeof(line))line[used++]=c;
        }
        if(rc)(void)api->thread_wait(0,0,5);else api->yield();   /* nothing came: rest */
    }
}
void remote_dbg_session(void* state){
    dbg=state;
    /* The gated table, as apps use: the raw one runs driver code with preemption
       enabled, and a task switch inside the TCP engine corrupts its timing. */
    api=kernel_api_user_table();
    int reported=0;
    for(;;){
        const char* target=dbg->host;char found[16];
        int rc=connect_to(target);
        if(rc&&!discover(found)){target=found;rc=connect_to(target);}
        if(rc){
            if(!reported){reported=1;
                terminal_print("RDBG: waiting for ");terminal_print(dbg->host);terminal_print(" (retrying)...\n");}
            sleep_ms(3000);continue;
        }
        terminal_print("RDBG: connected to ");terminal_print(target);terminal_print("\n");
        reported=0;session();close_connection();
        terminal_print("RDBG: connection closed, reconnecting.\n");
        sleep_ms(1000);
    }
}
