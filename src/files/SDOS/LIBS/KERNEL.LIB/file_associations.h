#ifndef SDOS_FILE_ASSOCIATIONS_H
#define SDOS_FILE_ASSOCIATIONS_H
#include "user_api.h"
#include "user_home.h"
#define ASSOC_USER SDOS_USER_SETTINGS "/ASSOC.INI"
static inline usize assoc_len(const char* s){usize n=0;while(s[n])n++;return n;}
static inline int assoc_copy(char* d,const char* s,usize cap){usize n=assoc_len(s);if(n>=cap)return -1;for(usize i=0;i<=n;i++)d[i]=s[i];return 0;}
static inline int assoc_equal(const char* a,const char* b){while(*a&&*b){char x=*a++,y=*b++;if(x>='A'&&x<='Z')x+=32;if(y>='A'&&y<='Z')y+=32;if(x!=y)return 0;}return *a==*b;}
static inline int assoc_key(const char* path,int gui,char out[40]){
    const char* ext=0;for(const char* p=path;*p;p++){if(*p=='/')ext=0;if(*p=='.')ext=p+1;}
    if(!ext||!*ext||assoc_len(ext)>31)return -1;assoc_copy(out,gui?"gui.":"text.",40);usize n=assoc_len(out);
    for(;*ext;ext++){char c=*ext;if(c>='A'&&c<='Z')c+=32;if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')))return -1;out[n++]=c;}out[n]=0;return 0;
}
static inline void assoc_lookup_file(const struct KernelApi* a,const char* file,const char* key,char handler[512]){
    usize size=0,n=0;if(a->fs_get_file_size(file,&size)||size>16384)return;
    char* data=a->mem_alloc(size+1);if(!data)return;
    if(!a->fs_read_file(file,data,size,&n)){data[n]=0;char* p=data;
        while(*p){char* line=p;while(*p&&*p!='\n'&&*p!='\r')p++;if(*p)*p++=0;
            char* eq=line;while(*eq&&*eq!='=')eq++;if(*eq){*eq++=0;if(assoc_equal(line,key))assoc_copy(handler,eq,512);}}
    }a->mem_free(data);
}
static inline int assoc_get(const struct KernelApi* a,const char* path,int gui,char handler[512]){
    char key[40];handler[0]=0;if(assoc_key(path,gui,key))return -1;
    assoc_lookup_file(a,"/SDOS/CONFIG/ASSOC.INI",key,handler);assoc_lookup_file(a,ASSOC_USER,key,handler);return *handler?0:-1;
}
static inline int assoc_set(const struct KernelApi* a,const char* path,int gui,const char* handler){
    char key[40],line[560];if(assoc_key(path,gui,key)||assoc_len(handler)>500)return -1;
    for(const char* p=handler;*p;p++)if(*p=='\n'||*p=='\r')return -1;
    assoc_copy(line,key,sizeof(line));usize n=assoc_len(line);line[n++]='=';assoc_copy(line+n,handler,sizeof(line)-n);n=assoc_len(line);line[n++]='\n';
    sdos_ensure_home(a);usize size=0;if(a->fs_get_file_size(ASSOC_USER,&size))return a->fs_write_file(ASSOC_USER,line,n);
    /* Compact replaced entries rather than growing the settings file forever. */
    if(size>16384)return -1;char* data=a->mem_alloc(size+1);char* result=a->mem_alloc(size+n+1);if(!data||!result){if(data)a->mem_free(data);if(result)a->mem_free(result);return -1;}
    usize got=0,out=0;int rc=-1;if(!a->fs_read_file(ASSOC_USER,data,size,&got)){data[got]=0;char* p=data;
        while(*p){char* first=p;while(*p&&*p!='\n'&&*p!='\r')p++;char end=*p;*p=0;char* eq=first;while(*eq&&*eq!='=')eq++;int same=0;if(*eq){*eq=0;same=assoc_equal(first,key);*eq='=';}
            if(!same){for(char* q=first;*q;q++)result[out++]=*q;result[out++]='\n';}if(end)p++;}
        for(usize i=0;i<n;i++)result[out++]=line[i];if(out<=16384)rc=a->fs_write_file(ASSOC_USER,result,out);
    }a->mem_free(data);a->mem_free(result);return rc;
}
static inline int assoc_quote(char* out,const char* path,usize cap){usize n=assoc_len(path);if(n+3>cap)return -1;out[0]='"';for(usize i=0;i<n;i++){if(path[i]=='"'||path[i]=='\n'||path[i]=='\r')return -1;out[i+1]=path[i];}out[n+1]='"';out[n+2]=0;return 0;}
static inline int assoc_launch_handler(const struct KernelApi* a,const char* handler,const char* file,int gui){
    int text=0;const char* t="terminal:";int i=0;while(t[i]&&handler[i]==t[i])i++;if(!t[i]){text=1;handler+=i;}
    if(handler[0]!='/'&&handler[0]!='~')return -1;
    char args[1024],program[512],absolute[512];if(sdos_expand_home_for(a,handler,program,sizeof(program))||sdos_expand_home_for(a,file,absolute,sizeof(absolute)))return -1;
    file=absolute;
    const char* suffix=program;for(const char* p=program;*p;p++)if(*p=='/')suffix=p+1;
    if(assoc_equal(suffix,"BROWSER.BIN")){char url[520];assoc_copy(url,"file://",sizeof(url));if(assoc_copy(url+7,file,sizeof(url)-7)||assoc_quote(args,url,sizeof(args)))return -1;}
    else if(assoc_quote(args,file,sizeof(args)))return -1;
    if(gui&&text){char command[1024];assoc_copy(command,"-c ",sizeof(command));if(assoc_quote(command+3,program,sizeof(command)-3))return -1;usize n=assoc_len(command);command[n++]=' ';if(assoc_copy(command+n,args,sizeof(command)-n))return -1;return a->proc_spawn("/SDOS/GUI/CORE/GUI_TERM.BIN",command,1)<0?-1:0;}
    return gui?(a->proc_spawn(program,args,1)<0?-1:0):a->run_bin_with_args(program,args);
}
static inline int assoc_launch(const struct KernelApi* a,const char* path,int gui){char handler[512];if(assoc_get(a,path,gui,handler))return -2;return assoc_launch_handler(a,handler,path,gui);}
#endif
