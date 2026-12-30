/* A signed-in SSH client that goes on using a channel the server has closed: nothing may start in it,
   because nobody would end it. No network: a connection that is "dead" sends nothing. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/files/SDOS/TERM/TOOLS/SSHD.BIN/main.c"
static int blocks,terminals;
static void* take(usize n){blocks++;return malloc(n);}
static void give(void* p){if(p){blocks--;free(p);}}
static int terminal(u32 op,struct PtyRequest* r,usize n){(void)n;if(op==PTY_OPEN){terminals++;r->id=1;}if(op==PTY_CLOSE)terminals--;return 0;}
static void ask(struct Conn* c,struct Channel* list,int type,const char* what,const char* detail){
    static u8 p[200];usize n=0;struct UserInfo user;memset(&user,0,sizeof(user));put_be32(p,0);n=4;
    if(what){put_be32(p+n,(u32)strlen(what));n+=4;memcpy(p+n,what,strlen(what));n+=strlen(what);p[n++]=0;}
    if(detail){put_be32(p+n,(u32)strlen(detail));n+=4;memcpy(p+n,detail,strlen(detail));n+=strlen(detail);}
    c->p=p;c->n=n;c->at=0;c->bad=0;message(c,list,type,&user);
}
int main(void){
    static struct Conn c;static struct Channel list[CHANNELS];static struct KernelApi a;int bad=0;
    a.mem_alloc=take;a.mem_free=give;*(void**)&a.pty_control=(void*)terminal;api=&a;c.dead=1;
    for(int sftp=0;sftp<2;sftp++){
        const char* what=sftp?"subsystem":"shell";const char* detail=sftp?"sftp":0;
        memset(list,0,sizeof(list));list[0].used=1;list[0].in=take(WINDOW);
        ask(&c,list,98,what,detail);
        if(blocks+terminals!=2){printf("FAIL %s does not start\n",what);bad=1;}
        channel_close(&c,&list[0],1);
        if(blocks+terminals!=1){printf("FAIL %s is not ended\n",what);bad=1;}
        ask(&c,list,98,what,detail);ask(&c,list,97,0,0);
        if(blocks||terminals||list[0].used){printf("FAIL %s: %d blocks and %d terminals stay behind\n",what,blocks,terminals);bad=1;blocks=terminals=0;}
    }
    if(!bad)puts("PASS nothing starts in a closed SSH channel");
    return bad;
}
