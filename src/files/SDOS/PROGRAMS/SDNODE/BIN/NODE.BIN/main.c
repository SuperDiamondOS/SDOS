#include "user_api.h"

static int equal(const char* a,const char* b){while(*a && *a==*b){a++;b++;}return *a==*b;}
static int token(const char** input,char* out,unsigned cap) {
    const char* p=*input;while(*p==' ')p++;
    char quote=0;if(*p=='"' || *p=='\'')quote=*p++;
    unsigned n=0;while(*p && (quote?*p!=quote:*p!=' ')){if(n+1>=cap)return -1;out[n++]=*p++;}
    if(quote){if(*p!=quote)return -1;p++;}out[n]=0;while(*p==' ')p++;*input=p;return 0;
}
void app_main(const struct KernelApi* api) {
    const char* args=api->get_command_line();char file[1024],source[2048];const char* code=0;
    if(token(&args,file,sizeof(file)))goto help;
    if(equal(file,"--version") || equal(file,"-v")){
#ifdef SDOS_ARM32
        api->print("SDNode 0.1 / QuickJS 2026-06-04 (arm32, Node API subset)\n");
#elif defined(SDOS_X86_64)
        api->print("SDNode 0.1 / QuickJS 2026-06-04 (x86_64, Node API subset)\n");
#else
        api->print("SDNode 0.1 / QuickJS 2026-06-04 (i686, Node API subset)\n");
#endif
        return;
    }
    if(!*file || equal(file,"--help") || equal(file,"-h"))goto help;
    if(equal(file,"-e")) {if(token(&args,source,sizeof(source)))goto help;code=source;file[0]='[';file[1]='e';file[2]='v';file[3]='a';file[4]='l';file[5]=']';file[6]=0;}
    if(!api->lib_open || !api->lib_get_export || !api->fs_read_area){api->print("NODE: kernel APIs unavailable.\n");return;}
    int handle=api->lib_open("/SDOS/LIBS/LANG/QUICKJS.LIB");
    if(handle<=0){api->print("NODE: cannot load /SDOS/LIBS/LANG/QUICKJS.LIB\n");return;}
    int (*run)(const struct KernelApi*,const char*,const char*,const char*)=api->lib_get_export(handle,"sdnode_run");
    if(!run)api->print("NODE: sdnode_run export missing.\n");
    else {int rc=run(api,file,code,args);if(rc)api->print("NODE: script exited with an error or nonzero status.\n");}
    api->lib_close(handle);return;
help:
    api->print("SDNode: JavaScript with a Node-style API subset.\nNODE /path/script.js [arguments]\nNODE -e \"console.log(1+2)\"\nNODE --version\nEscape interrupts a running script.\n");
}
