#ifndef SDOS_USER_HOME_H
#define SDOS_USER_HOME_H
#define SDOS_HOME "~"
#define SDOS_DESKTOP SDOS_HOME "/desktop"
#define SDOS_USER_SETTINGS SDOS_HOME "/.AppData/SDOS/settings"
#define SDOS_BROWSER_DATA SDOS_HOME "/.AppData/SDOS/browser"

/* No shared scratch storage: callers may resolve two paths or be preempted. */
static inline int sdos_expand_home(const char* path,char* out,unsigned long capacity){
    unsigned long n=0;
    if(!path||!out||!capacity)return -1;
    if(path[0]=='~'){
        const char* home="/home/root";
        if(path[1]&&path[1]!='/')return -1;
        while(*home){if(n+1>=capacity)return -1;out[n++]=*home++;}
        path++;
    }
    while(*path){if(n+1>=capacity)return -1;out[n++]=*path++;}
    out[n]=0;return 0;
}
#ifdef USER_API_H
static inline int sdos_expand_home_for(const struct KernelApi* a,const char* path,char* out,unsigned long cap){
    if(path&&*path=='~'&&a->user_control){
        struct UserInfo info;if(a->user_control(USER_CURRENT,0,&info,sizeof(info)))return -1;
        if(path[1]&&path[1]!='/')return -1;
        unsigned long n=0;const char* h=info.home;
        while(*h){if(n+1>=cap)return -1;out[n++]=*h++;}path++;
        while(*path){if(n+1>=cap)return -1;out[n++]=*path++;}out[n]=0;return 0;
    }
    return sdos_expand_home(path,out,cap);
}
static inline void sdos_ensure_home(const struct KernelApi* a){
    static const char* paths[]={"/home",SDOS_HOME,SDOS_DESKTOP,SDOS_HOME "/.AppData",
        SDOS_HOME "/.AppData/SDOS",SDOS_USER_SETTINGS,SDOS_BROWSER_DATA};
    if(!a->fs_mkdir||!a->fs_is_dir)return;
    for(unsigned i=0;i<sizeof(paths)/sizeof(paths[0]);i++)
        if(!a->fs_is_dir(paths[i]))a->fs_mkdir(paths[i]);
}
#endif
#endif
