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
     SCREEN                  -> TXT (text console cells)
     SHOT                    -> SHOT (linear framebuffer)
     PEEK <hex addr> <len>   -> MEM (len <= 65536; bad addresses fault!)
     INFO                    -> MSG uptime / ticks
     REBOOT                  reboots the machine
   If HOST does not resolve, the client broadcasts "SDOS_RDBG?" on UDP to
   the same port; the server replies "SDOS_RDBG <ipv4>". */
#include "remote_dbg.h"
#include "../kernel_api/kernel_api.h"
#include "../desktop/desktop.h"
#include "../textdisp/textdisp.h"
#include "../monitors/monitors.h"
extern const struct KernelApi* kernel_api_user_table(void);
extern int kernel_api_video_snapshot(const u8** pixels,int* stride,int* width,int* height) __attribute__((weak));
#include "../../../files/SDOS/LIBS/NET/TCP.LIB/transport.h"

#define RING_SIZE (128U*1024U)
static char ring[RING_SIZE];
static volatile u32 ring_head;            /* total characters ever written */
static char keys[1024];
static volatile u32 key_head,key_tail;
static char host[128];
static u16 port=7777;
static int configured,started;

void remote_dbg_tap(char c){ring[ring_head%RING_SIZE]=c;ring_head++;}
char remote_dbg_take_key(void){
    if(key_tail==key_head)return 0;
    char c=keys[key_tail%sizeof(keys)];key_tail++;return c;
}
static void push_key(char c){if(key_head-key_tail<sizeof(keys))keys[key_head++%sizeof(keys)]=c;}

void remote_dbg_configure(const char* text,usize n){
    configured=0;port=7777;
    usize colon=n;for(usize i=0;i<n;i++)if(text[i]==':')colon=i;
    if(!colon||colon>=sizeof(host))return;
    for(usize i=0;i<colon;i++){char c=text[i];if((u8)c<=32||c=='/'||c=='\\')return;host[i]=c;}
    host[colon]=0;
    if(colon<n){u32 p=0;if(colon+1==n)return;
        for(usize i=colon+1;i<n;i++){if(text[i]<'0'||text[i]>'9')return;p=p*10+(u32)(text[i]-'0');if(p>65535)return;}
        if(!p)return;port=(u16)p;}
    configured=1;
}

/* ---- helpers -------------------------------------------------------- */
static const struct KernelApi* api;
static u32 handle;
static usize length(const char* s){usize n=0;while(s[n])n++;return n;}
static void append(char* out,usize cap,const char* s){usize n=length(out);while(*s&&n+1<cap)out[n++]=*s++;out[n]=0;}
static void append_u(char* out,usize cap,u32 v,int base){
    char t[12];int n=0;do{u32 d=v%(u32)base;t[n++]=(char)(d<10?'0'+d:'a'+d-10);v/=(u32)base;}while(v);
    char r[13];int i=0;while(n)r[i++]=t[--n];r[i]=0;append(out,cap,r);
}
static void sleep_ms(u32 ms){u32 start=api->uptime_ms();while(api->uptime_ms()-start<ms)api->yield();}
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
static int cmd_shot(void){
    /* Graphics mode: the last 8-bit canvas presented to the monitors. */
    const u8* pixels;int stride,w,h;
    int have=!monitors_last_frame(&pixels,&stride,&w,&h)||
             (kernel_api_video_snapshot&&!kernel_api_video_snapshot(&pixels,&stride,&w,&h));
    if(have&&w>0&&h>0&&stride>=w){
        static u8 palette[768];monitors_current_palette(palette);
        char line[96];line[0]=0;append(line,sizeof(line),"SHOT8 ");
        append_u(line,sizeof(line),(u32)w,10);append(line,sizeof(line)," ");append_u(line,sizeof(line),(u32)h,10);
        append(line,sizeof(line)," ");append_u(line,sizeof(line),768U+(u32)(w*h),10);append(line,sizeof(line),"\n");
        if(send_line(line)||send_raw(palette,768))return -1;
        for(int y=0;y<h;y++)if(send_raw(pixels+(usize)y*(usize)stride,(usize)w))return -1;
        return 0;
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
    for(u32 y=0;y<f.height;y++)if(send_raw((const void*)(f.framebuffer+(usize)y*f.pitch),f.width*4))return -1;
    return 0;
}
static int cmd_peek(const char* args){
    usize address=parse_hex(&args),n=parse_dec(&args);
    if(!n||n>65536)return send_line("ERR PEEK <hex address> <1..65536>\n");
    char line[96];line[0]=0;append(line,sizeof(line),"MEM ");
    char hex[20];hex[0]=0;
    for(int shift=(int)sizeof(usize)*8-4;shift>=0;shift-=4){char d[2]={"0123456789abcdef"[(address>>shift)&15],0};append(hex,sizeof(hex),d);}
    append(line,sizeof(line),hex);append(line,sizeof(line)," ");append_u(line,sizeof(line),(u32)n,10);append(line,sizeof(line),"\n");
    return send_line(line)||send_raw((const void*)address,n);
}
static void cmd_keys(const char* s){
    while(*s){char c=*s++;
        if(c=='\\'&&*s){char e=*s++;
            if(e=='n')c='\n';else if(e=='r')c='\r';else if(e=='t')c='\t';else if(e=='b')c=8;else if(e=='e')c=27;
            else if(e=='x'&&hexval(s[0])>=0&&hexval(s[1])>=0){c=(char)(hexval(s[0])*16+hexval(s[1]));s+=2;}
            else c=e;}
        push_key(c);}
}
static int command(const char* line){
    if(starts(line,"PING"))return send_line("MSG PONG\n");
    if(starts(line,"KEYS")){cmd_keys(line[4]?line+5:line+4);return 0;}
    if(starts(line,"SCREEN"))return cmd_screen();
    if(starts(line,"SHOT"))return cmd_shot();
    if(starts(line,"PEEK"))return cmd_peek(line+4);
    if(starts(line,"INFO")){char m[128]="MSG uptime_ms=";append_u(m,sizeof(m),api->uptime_ms(),10);
        append(m,sizeof(m)," console_bytes=");append_u(m,sizeof(m),ring_head,10);append(m,sizeof(m),"\n");return send_line(m);}
    if(starts(line,"REBOOT")){send_line("MSG rebooting\n");sleep_ms(200);if(api->power_reboot)api->power_reboot();return 0;}
    return send_line("ERR unknown command\n");
}

/* ---- connection ----------------------------------------------------- */
static int discover(char out[16]){
    struct NetTransportRequest r={NET_TRANSPORT_VERSION,0,0,0,{0},0,0,0,0};
    if(api->net_transport(NET_UDP_OPEN,&r,sizeof(r)))return -1;
    u32 udp=r.handle;int found=-1;
    static const char probe[]="SDOS_RDBG?";
    struct NetTransportRequest s={NET_TRANSPORT_VERSION,udp,0,port,{255,255,255,255},(void*)probe,sizeof(probe)-1,0,0};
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
    struct NetTransportRequest r={NET_TRANSPORT_VERSION,0,target,port,{0},0,0,0,5000};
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
    u32 sent=ring_head>RING_SIZE?ring_head-RING_SIZE:0;   /* whole backlog */
    static char line[1024];usize used=0;
    for(;;){
        while(sent!=ring_head){
            u32 head=ring_head,n=head-sent;
            if(n>RING_SIZE){sent=head-RING_SIZE;n=RING_SIZE;}
            u32 at=sent%RING_SIZE;if(n>RING_SIZE-at)n=RING_SIZE-at;if(n>4096)n=4096;
            if(send_block("OUT",ring+at,n))return;
            sent+=n;
        }
        char in[512];
        struct NetTransportRequest r={NET_TRANSPORT_VERSION,handle,0,0,{0},in,sizeof(in),0,30};
        int rc=api->net_transport(NET_TCP_RECV,&r,sizeof(r));
        if(rc==1||rc<0)return;                  /* EOF or error */
        if(rc==0)for(usize i=0;i<r.transferred;i++){
            char c=in[i];
            if(c=='\n'){line[used]=0;if(used&&line[used-1]=='\r')line[used-1]=0;used=0;if(command(line))return;}
            else if(used+1<sizeof(line))line[used++]=c;
        }
        api->yield();
    }
}
static void thread(void* arg){
    (void)arg;
    /* The gated table, as apps use: the raw one runs driver code with preemption
       enabled, and a task switch inside the TCP engine corrupts its timing. */
    api=kernel_api_user_table();
    int reported=0;
    for(;;){
        const char* target=host;char found[16];
        int rc=connect_to(target);
        if(rc&&!discover(found)){target=found;rc=connect_to(target);}
        if(rc){
            if(!reported){reported=1;
                terminal_print("RDBG: waiting for ");terminal_print(host);terminal_print(" (retrying)...\n");}
            sleep_ms(3000);continue;
        }
        terminal_print("RDBG: connected to ");terminal_print(target);terminal_print("\n");
        reported=0;session();close_connection();
        terminal_print("RDBG: connection closed, reconnecting.\n");
        sleep_ms(1000);
    }
}
void remote_dbg_start(void){
    if(!configured||started)return;
    started=1;
    if(kernel_api_thread_create(thread,0,64U*1024U)<0){started=0;terminal_print("RDBG: could not start thread.\n");}
    else{terminal_print("RDBG: remote debugging enabled for ");terminal_print(host);terminal_print("\n");}
}
