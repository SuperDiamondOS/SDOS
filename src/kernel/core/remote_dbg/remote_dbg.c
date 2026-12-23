/* Remote debugging, the part that must exist from the first console character
   on: the output ring, injected keys and the configuration. The connection
   itself is a kernel module (remote_dbg_session.c). */
#include "remote_dbg.h"
#include "../kernel_api/kernel_api.h"
#include "../modules/modules.h"
#include "../terminal/terminal.h"

static struct RemoteDbg dbg; /* zeroed: it must not take space in the file */
static int started;

void remote_dbg_tap(char c){dbg.ring[dbg.ring_head%RDBG_RING_SIZE]=c;dbg.ring_head++;}
char remote_dbg_take_key(void){
    if(dbg.key_tail==dbg.key_head)return 0;
    char c=dbg.keys[dbg.key_tail%sizeof(dbg.keys)];dbg.key_tail++;return c;
}
int remote_dbg_take_scan(void){
    if(dbg.scan_tail==dbg.scan_head)return -1;
    int c=dbg.scans[dbg.scan_tail%sizeof(dbg.scans)];dbg.scan_tail++;return c;
}
int remote_dbg_take_mouse(struct RemoteMouse* out){
    if(dbg.mouse_tail==dbg.mouse_head)return 0;
    *out=dbg.mouse[dbg.mouse_tail%64U];dbg.mouse_tail++;return 1;
}
void remote_dbg_configure(const char* text,usize n){
    dbg.host[0]=0;dbg.port=7777;
    usize colon=n;for(usize i=0;i<n;i++)if(text[i]==':')colon=i;
    if(!colon||colon>=sizeof(dbg.host))return;
    char host[sizeof(dbg.host)];
    for(usize i=0;i<colon;i++){char c=text[i];if((u8)c<=32||c=='/'||c=='\\')return;host[i]=c;}
    host[colon]=0;
    if(colon<n){u32 p=0;if(colon+1==n)return;
        for(usize i=colon+1;i<n;i++){if(text[i]<'0'||text[i]>'9')return;p=p*10+(u32)(text[i]-'0');if(p>65535)return;}
        if(!p)return;
        dbg.port=(u16)p;}
    for(usize i=0;i<=colon;i++)dbg.host[i]=host[i];
}

void remote_dbg_start(void){
    if(!dbg.host[0]||started||kernel_module_load("RDBG",terminal_print))return;
    started=1;
    if(kernel_api_thread_create(remote_dbg_session,&dbg,64U*1024U)<0){started=0;terminal_print("RDBG: could not start thread.\n");}
    else{terminal_print("RDBG: remote debugging enabled for ");terminal_print(dbg.host);terminal_print("\n");}
}
