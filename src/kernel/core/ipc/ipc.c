/* Calls between programs (ipc_api.h). Nothing here yields except task_wait(), at a point where
   the task may also be ended: everything is in the lists then, and ipc_release_owner() finds it. */
#include "ipc.h"
#include "ipc_api.h"
#include "task.h"
#include "users.h"
#include "kernel_api.h"
#define PORT_MAX 128
#define CALL_MAX 256
#define IPC_SPACE 0x49504300U       /* task_wait: not the pid of a program */
extern int kernel_api_process_task(int task) __attribute__((weak));
int arm_pid(void) __attribute__((weak));
int kernel_api_proc_getpid(void) __attribute__((weak));
struct Port { struct Port* next; int task; char name[IPC_NAME_MAX]; };
enum { WAITING, TAKEN, ANSWERED };
struct Call {
    struct Call* next;
    struct Port* port;              /* 0: it closed */
    int task,pid,state;
    u32 id,uid,owner,superadmin,length;
    char* data;                     /* the question, then the answer */
};
static struct Port* ports;
static struct Call *calls,**calls_end=&calls;
static int port_count,call_count;
static u32 next_id;

static int same(const char* a,const char* b) { while(*a&&*a==*b){a++;b++;} return *a==*b; }
static void copy(char* to,const char* from,usize n) { for(usize i=0;i<n;i++)to[i]=from[i]; }
static int program(int task) { return kernel_api_process_task?kernel_api_process_task(task):task; }
static int name_ok(const char* s) {
    usize n=0;
    for(;n<IPC_NAME_MAX&&s[n];n++) {
        char c=s[n];
        if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='.'||c=='_'||c=='-'))return 0;
    }
    return n&&n<IPC_NAME_MAX;
}
static struct Port* port_named(const char* name) {
    struct Port* p=ports;
    while(p&&!same(p->name,name))p=p->next;
    return p;
}
static void port_close(struct Port* p) {
    struct Port** at=&ports;
    while(*at!=p)at=&(*at)->next;
    *at=p->next;port_count--;
    for(struct Call* c=calls;c;c=c->next)if(c->port==p) {
        c->port=0;
        if(c->state!=ANSWERED)(void)task_wake((usize)c,IPC_SPACE,1);
    }
    kernel_api_mem_free(p);
}
static void call_drop(struct Call* call) {
    struct Call** at=&calls;
    while(*at!=call)at=&(*at)->next;
    *at=call->next;if(!*at)calls_end=at;
    call_count--;
    kernel_api_mem_free(call->data);kernel_api_mem_free(call);
}
void ipc_release_owner(int task) {
    for(struct Port* p=ports;p;){struct Port* next=p->next;if(p->task==task)port_close(p);p=next;}
    for(struct Call* c=calls;c;){struct Call* next=c->next;if(c->task==task)call_drop(c);c=next;}
}
/* What is left of timeout_ms since start, in steps so that no wait is lost for good. */
static u32 rest(u32 start,u32 timeout_ms) {
    if(timeout_ms==IPC_FOREVER)return 1000;
    u32 past=task_millis()-start;
    return past>=timeout_ms?0:timeout_ms-past<1000?timeout_ms-past:1000;
}
static int port_open(const char* name) {
    static const char reserved[]="sdos.";
    unsigned i=0;u32 uid,groups;
    while(reserved[i]&&name[i]==reserved[i])i++;
    if(!users_identity(&uid,&groups)||(!reserved[i]&&!(groups&1U)))return IPC_DENIED;
    if(port_named(name))return IPC_TAKEN;
    struct Port* p=port_count<PORT_MAX?kernel_api_mem_alloc(sizeof(*p)):0;
    if(!p)return IPC_FULL;
    p->task=program(task_current());copy(p->name,name,IPC_NAME_MAX);
    p->next=ports;ports=p;port_count++;
    return 0;
}
/* capacity: as it was checked. The program could change it while this waits. */
static int call_port(struct IpcMessage* m,u32 capacity) {
    struct Port* p=port_named(m->port);u32 groups,start=task_millis(),timeout=m->timeout_ms;
    if(!p)return IPC_NO_PORT;
    if(m->length>capacity)return IPC_INVALID;
    struct Call* c=call_count<CALL_MAX?kernel_api_mem_alloc(sizeof(*c)):0;
    if(!c)return IPC_FULL;
    *c=(struct Call){.port=p,.task=task_current(),.id=++next_id,.length=m->length};
    c->pid=kernel_api_proc_getpid?kernel_api_proc_getpid():arm_pid?arm_pid():0;
    c->data=kernel_api_mem_alloc(c->length?c->length:1);
    if(!c->data||!users_identity(&c->uid,&groups)) {
        int full=!c->data;kernel_api_mem_free(c->data);kernel_api_mem_free(c);
        return full?IPC_FULL:IPC_DENIED;
    }
    c->owner=users_owner(c->uid);c->superadmin=groups&1U;copy(c->data,m->data,c->length);
    *calls_end=c;calls_end=&c->next;call_count++;
    (void)task_wake((usize)p,IPC_SPACE,1);
    int result=0;
    while(c->state!=ANSWERED) {
        u32 ms=rest(start,timeout);
        if(!c->port){result=IPC_NO_PORT;break;}
        if(!ms){result=IPC_TIMEOUT;break;}
        (void)task_wait((usize)c,IPC_SPACE,ms);
    }
    if(!result) {
        m->length=c->length;m->id=c->id;
        if(c->length>capacity)result=IPC_SMALL;else copy(m->data,c->data,c->length);
    }
    call_drop(c);
    return result;
}
static int receive(struct IpcMessage* m,u32 capacity) {
    u32 start=task_millis(),timeout=m->timeout_ms;char name[IPC_NAME_MAX];
    copy(name,m->port,sizeof(name));
    for(;;) {
        struct Port* p=port_named(name);
        if(!p||p->task!=program(task_current()))return IPC_NO_PORT;
        for(struct Call* c=calls;c;c=c->next)if(c->port==p&&c->state==WAITING) {
            m->length=c->length;m->id=c->id;m->pid=c->pid;m->uid=c->uid;m->owner=c->owner;m->superadmin=c->superadmin;
            if(c->length>capacity)return IPC_SMALL;
            copy(m->data,c->data,c->length);c->state=TAKEN;
            return 0;
        }
        u32 ms=rest(start,timeout);
        if(!ms)return IPC_TIMEOUT;
        (void)task_wait((usize)p,IPC_SPACE,ms);
    }
}
static int reply(const struct IpcMessage* m) {
    if(m->length>m->capacity)return IPC_INVALID;
    struct Call* c=calls;
    while(c&&c->id!=m->id)c=c->next;
    if(!c||c->state!=TAKEN||!c->port||c->port->task!=program(task_current()))return IPC_GONE;
    char* data=kernel_api_mem_alloc(m->length?m->length:1);
    if(!data)return IPC_FULL;
    copy(data,m->data,m->length);
    kernel_api_mem_free(c->data);c->data=data;c->length=m->length;c->state=ANSWERED;
    (void)task_wake((usize)c,IPC_SPACE,1);
    return 0;
}
int ipc_control(u32 operation,void* message,usize size) {
    struct IpcMessage* m=message;
    if(!m||size<sizeof(*m)||m->size!=sizeof(*m)||m->capacity>IPC_DATA_MAX||m->capacity>size-sizeof(*m))return IPC_INVALID;
    if(operation==IPC_REPLY)return reply(m);
    if(!name_ok(m->port))return IPC_INVALID;
    if(operation==IPC_OPEN)return port_open(m->port);
    if(operation==IPC_CALL)return call_port(m,m->capacity);
    if(operation==IPC_RECEIVE)return receive(m,m->capacity);
    if(operation!=IPC_CLOSE)return IPC_INVALID;
    struct Port* p=port_named(m->port);
    if(!p||p->task!=program(task_current()))return IPC_NO_PORT;
    port_close(p);
    return 0;
}