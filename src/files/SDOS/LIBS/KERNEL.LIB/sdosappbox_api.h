#ifndef SDOS_APPBOX_API_H
#define SDOS_APPBOX_API_H
/* SDOSAppBox: installs programs from .zip files and runs each one as an app user (users_api.h) that
   can only read its own program folder and only write its own data folder. The service answers
   at an IPC port (ipc_api.h); everything here is one struct AppBoxMessage there and back. */
#define APPBOX_PORT "sdos.appbox"
#define APPBOX_SERVICE "/SDOS/SDOSAPPBOX/SERVICE.BIN"
#define APPBOX_DETACHED "--detached"          /* it outlives the program that starts it */
#define APPBOX_PROMPT "/SDOS/SDOSAPPBOX/PROMPT.BIN"
#define APPBOX_ADMIN_GROUP "sdosappbox_app_admin"
#define APPBOX_DATA_FOLDER "sdosappboxappdata"  /* in the home of each user */

#define APPBOX_BEGIN 1U        /* number: size of the .zip; number out: token for the next two */
#define APPBOX_DATA 2U         /* number: token; the next bytes of the .zip behind the struct */
#define APPBOX_INSTALL 3U      /* number: token; flags, user. Returns when it is installed or refused */
#define APPBOX_LIST 4U         /* index, user: an installed app, APPBOX_NOT_FOUND after the last */
#define APPBOX_OPEN 5U         /* id, key: auid, path, args, flags out, for USER_APP_RUN */
#define APPBOX_REMOVE 6U       /* id, user. The data folder stays */
/* Icons on the desktop without files. Every app has one with the key "main"; it can change that and
   add more while it runs. id is not needed there: the service knows who calls. */
#define APPBOX_ICON_LIST 7U    /* index: id, key, name, icon out; number out changes with every change */
#define APPBOX_ICON_SET 8U     /* key (a-z 0-9 - _), name, icon (a PNG or JPG of the app, or ""), args */
#define APPBOX_ICON_REMOVE 9U  /* key */
#define APPBOX_QUESTION 10U    /* the next two are only for APPBOX_PROMPT */
                               /* QUESTION: flags out 1: about a permission (key, args: what it is) */
#define APPBOX_ANSWER 11U      /* index: 1 yes, 0 no, 2 closed without an answer */
#define APPBOX_PROGRESS 12U    /* only for APPBOX_PROMPT, after yes: index out: how much of 1000 is
                                  installed; flags out 1: it ended, text: why not, or "" */
/* Permissions: the names in USER_RIGHT_LIST (users_api.h), like INTERNET. Apps use SDOSAPPBOX.LIB. */
#define APPBOX_PERMISSION 13U  /* for apps: key. Asks the person unless there is an answer. 0: granted, else APPBOX_REFUSED */
#define APPBOX_PERMISSION_SET 14U /* id, user, key; index: 1 granted, 0 refused, 2 ask again */
#define APPBOX_PERMISSION_GET 15U /* id, user: number out: USER_RIGHT_ bits that are granted, flags out: refused */

#define APPBOX_NO_PROMPT 1U    /* INSTALL: do not ask. Only for superadmin and APPBOX_ADMIN_GROUP */
#define APPBOX_TERMINAL 2U     /* out: the app is used in a terminal, not in a window */
enum {
    APPBOX_DENIED=-1, APPBOX_INVALID=-2, APPBOX_NOT_FOUND=-3, APPBOX_FAILED=-4,
    APPBOX_REFUSED=-5,         /* the person said no */
    APPBOX_BUSY=-6,            /* the app is running, or too many are being installed */
    APPBOX_NO_SERVICE=-7       /* only from appbox_call() */
};
struct AppBoxMessage {
    unsigned int size,op,index,flags,number,auid;
    int result;                /* 0 or one of the above; text says more */
    char id[64],version[32],name[64],key[32],user[32];
    char path[256],args[256],icon[256],text[512];
};

#if defined(USER_API_H)&&defined(SDOS_IPC_API_H)
struct AppBoxCall { struct IpcMessage ipc; struct AppBoxMessage m; };
#define APPBOX_SEND (IPC_DATA_MAX-(unsigned int)sizeof(struct AppBoxMessage))   /* bytes for one APPBOX_DATA */
/* room is for data behind the struct (length bytes of it are used now). Returns result. */
static inline int appbox_call_data(const struct KernelApi* k,struct AppBoxCall* c,usize room,u32 length,u32 timeout_ms) {
    static const char port[]=APPBOX_PORT;
    if(!k->ipc_control)return APPBOX_NO_SERVICE;
    c->m.size=sizeof(c->m);c->m.result=0;
    c->ipc.size=sizeof(c->ipc);c->ipc.timeout_ms=timeout_ms;c->ipc.capacity=(u32)(sizeof(c->m)+room);c->ipc.length=(u32)sizeof(c->m)+length;
    for(usize i=0;i<sizeof(port);i++)c->ipc.port[i]=port[i];
    int rc=k->ipc_control(IPC_CALL,&c->ipc,sizeof(*c)+room);
    if(rc)return rc==IPC_NO_PORT?APPBOX_NO_SERVICE:rc==IPC_TIMEOUT?APPBOX_BUSY:APPBOX_FAILED;
    return c->ipc.length==sizeof(c->m)?c->m.result:APPBOX_FAILED;
}
static inline int appbox_call(const struct KernelApi* k,struct AppBoxCall* c,u32 timeout_ms) {return appbox_call_data(k,c,0,0,timeout_ms);}
static inline void appbox_text(char* to,const char* from,usize size) {usize n=0;while(from[n]&&n+1<size){to[n]=from[n];n++;}to[n]=0;}
static inline void appbox_message(struct AppBoxCall* c,u32 op,const char* id) {
    for(usize i=0;i<sizeof(*c);i++)((char*)c)[i]=0;
    c->m.op=op;appbox_text(c->m.id,id,sizeof(c->m.id));
}
/* Starts the service if it does not run. Only for superadmin; others need one that EZBOOT started. */
static inline int appbox_start(const struct KernelApi* k) {
    struct UserLaunchRequest r={0};struct UserLaunchResult out={0};struct AppBoxCall c;
    r.size=sizeof(r);
    appbox_text(r.path,APPBOX_SERVICE,sizeof(r.path));appbox_text(r.args,APPBOX_DETACHED,sizeof(r.args));
    if(k->user_control(USER_RUN_AS,(const struct UserRequest*)&r,(struct UserInfo*)&out,sizeof(out)))return -1;
    for(int i=0;i<100;i++) {
        appbox_message(&c,APPBOX_ICON_LIST,"");c.m.index=0xffffffffU;
        int rc=appbox_call(k,&c,1000);      /* busy: it still removes what an interrupted installation left */
        if(rc!=APPBOX_NO_SERVICE&&rc!=APPBOX_BUSY)return 0;
        if(k->thread_wait)(void)k->thread_wait(0,0,50);else k->yield();
    }
    return -1;
}
/* Runs an app of the current user. The pid, or one of the errors, then the reason is in c->m.text.
   key: the icon that was opened, or "main"; args replace those of the icon unless empty. */
static inline int appbox_run(const struct KernelApi* k,struct AppBoxCall* c,const char* id,const char* key,const char* args) {
    struct UserAppRequest r={0};
    appbox_message(c,APPBOX_OPEN,id);appbox_text(c->m.key,key,sizeof(c->m.key));
    int rc=appbox_call(k,c,20000);if(rc)return rc;
    r.size=sizeof(r);r.auid=c->m.auid;
    appbox_text(r.path,c->m.path,sizeof(r.path));appbox_text(r.args,*args?args:c->m.args,sizeof(r.args));
    if(k->user_control(USER_APP_RUN,(const struct UserRequest*)&r,(struct UserInfo*)&r,sizeof(r))||r.pid<=0) {
        appbox_text(c->m.text,"The program could not start.",sizeof(c->m.text));return APPBOX_FAILED;
    }
    return r.pid;
}
#endif
#endif
