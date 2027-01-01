#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/files/SDOS/TERM/TOOLS/NET.BIN/main.c"

static const char* command_line;
static char output[8192];
static usize output_size;
static unsigned calls;
static u32 last_operation,mode;
static int transport_error;
static u8 resolver[4]={10,0,2,3};
static void print_output(const char* text) {
    usize length=strlen(text);assert(output_size+length<sizeof(output));
    memcpy(output+output_size,text,length+1);output_size+=length;
}
static void put_output(char c){char text[2]={c,0};print_output(text);}
static const char* get_command(void){return command_line;}
static int transport(u32 operation,void* request,usize size) {
    struct NetTransportRequest* r=request;
    assert(size==sizeof(*r)&&r->version==NET_TRANSPORT_VERSION);
    if(operation==NET_IPV6_TEXT)return NET_TRANSPORT_UNSUPPORTED;
    last_operation=operation;calls++;
    if(transport_error)return transport_error;
    if(operation==NET_DNS_SET){memcpy(resolver,r->address,4);mode=NET_DNS_MANUAL;}
    else if(operation==NET_DNS_AUTO){memcpy(resolver,"\x0a\0\2\3",4);mode=NET_DNS_AUTOMATIC;}
    else assert(operation==NET_DNS_GET);
    memcpy(r->address,resolver,4);r->handle=mode;return 0;
}
static int debug_info(struct NetDebugInfo* debug) {
    memset(debug,0,sizeof(*debug));debug->available=1;debug->ipv4_configuration=2;
    memcpy(debug->dns,resolver,4);return 0;
}
static struct KernelApi api={.print=print_output,.put_char=put_output,.get_command_line=get_command,
    .net_transport=transport,.net_get_debug=debug_info};
static void run(const char* command) {
    command_line=command;output_size=0;output[0]=0;calls=0;app_main(&api);
}
int main(void) {
    run("SETDNS 1.1.1.1");assert(calls==1&&last_operation==NET_DNS_SET&&mode==NET_DNS_MANUAL);
    assert(strstr(output,"1.1.1.1 (manual)"));
    run("DEBUG");assert(calls==1&&last_operation==NET_DNS_GET);
    assert(strstr(output,"DNS: 1.1.1.1")&&strstr(output,"DNS mode: manual"));
    run("  setdns\tAuTo  ");assert(calls==1&&last_operation==NET_DNS_AUTO&&!mode);
    assert(strstr(output,"10.0.2.3 (automatic)"));
    run("DEBUG");assert(strstr(output,"DNS mode: automatic"));
    const char* bad[]={"SETDNS","SETDNS ?","SETDNS AUTO extra","SETDNS 1.1.1.1 extra",
        "SETDNS 1.1.1","SETDNS 1.1.1.1.1","SETDNS 256.1.1.1","SETDNS 9999999999.1.1.1",
        "SETDNS 1..1.1","SETDNS -1.1.1.1","SETDNS +1.1.1.1","SETDNS 1.1.1.1x",
        "SETDNS example.com","SETDNS 0.0.0.0","SETDNS 0.1.2.3","SETDNS 127.0.0.1",
        "SETDNS 224.0.0.1","SETDNS 255.255.255.255","SETDNS 1.1.1.1\n"};
    for(unsigned i=0;i<sizeof(bad)/sizeof(bad[0]);i++){run(bad[i]);assert(!calls&&output[0]);}
    char long_command[256];memset(long_command,' ',sizeof(long_command));
    memcpy(long_command,"SETDNS 1.1.1.1",14);long_command[255]=0;
    run(long_command);assert(!calls&&strstr(output,"too long"));
    transport_error=NET_TRANSPORT_PERMISSION;run("SETDNS 8.8.8.8");
    assert(calls==1&&strstr(output,"admin permission")&&!strstr(output,"DNS resolver:"));
    transport_error=NET_TRANSPORT_UNSUPPORTED;run("SETDNS 8.8.8.8");
    assert(strstr(output,"unavailable"));
    transport_error=0;api.net_transport=0;run("SETDNS 8.8.8.8");assert(!calls&&strstr(output,"unavailable"));
    api.net_transport=transport;run("HELP");assert(strstr(output,"SETDNS <IPv4|AUTO>"));
    puts("PASS: SETDNS CLI IPv4/AUTO/case/whitespace, malformed and oversized input, permission/unsupported errors and DEBUG mode");
    return 0;
}
