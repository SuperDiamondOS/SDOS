#include "platform.h"
#include "process.h"
#include "kernel_api.h"
#include "desktop.h"
#include "task.h"
#include "users.h"
#include "fat32.h"
#include "net_dispatch.h"
#include "ipc.h"
#include "sdosappbox_api.h"

#define STACK_BYTES (256U*1024U)
struct Capture {char* data;usize capacity,length;};
struct ArmProcess {struct ProcessInfo info;void* stack;void* image;user_entry_t entry;int result,waiter,reserved;struct Capture* capture;};
static struct ArmProcess boot_process;
static struct ArmProcess* process_at(int id) {
    return id==0?&boot_process:task_data(id,TASK_DATA_PROCESS);
}
static int next_pid;
static int find(int pid);
extern int kernel_api_load_app_image(const char*,void**,user_entry_t*);

void task_select(int id) {(void)id;}
/* No threads on arm32: every task is a process of its own. */
int kernel_api_process_task(int task) {return task;}
int arm_pid(void) {return process_at(task_current())->info.pid;}
const char* arm_args(void) {return process_at(task_current())->info.args;}
static int copy(char* dst,const char* src,usize cap) {
    usize i=0;if(!src)src="";
    while(src[i] && i+1<cap){dst[i]=src[i];i++;}
    dst[i]=0;return src[i]?-1:0;
}
static void process_entry(void) {
    int id=task_current();struct ArmProcess* p=process_at(id);
    struct VideoInfo old;arm_api.video_get_info(&old);
    const struct KernelApi* api=kernel_api_get_table();
    task_app_enter();
    p->entry(api);
    task_app_leave();
    arm_input_release(p->info.pid);
    desktop_release(id);
    net_transport_release_owner(id);ipc_release_owner(id);
    kernel_api_lib_release_owner(p->info.pid);
    kernel_api_mem_release_owner(p->info.pid);
    kernel_api_mem_free(p->image);p->image=0;
    if(!desktop_active() && old.mode==VIDEO_MODE_TEXT)arm_api.video_set_mode(VIDEO_MODE_TEXT);
    int parent=find(p->info.ppid)>=0?p->info.ppid:0;
    for(int i=1;i<task_capacity();i++)if(task_live(i)&&process_at(i)->info.ppid==p->info.pid)
        process_at(i)->info.ppid=parent;
    p->info.state=PROC_STATE_EXITED;p->info.exit_code=p->result;
    task_finish();
}
void task_reap_resources(void) {
    for(int id=1;id<task_capacity();id++) {
        struct ArmProcess* p=process_at(id);
        if(!p||p->reserved||id==task_current()||task_live(id))continue;
        void* stack=p->stack;p->stack=0;kernel_api_mem_free(stack);
    }
}
static int reserve_process(void) {
    task_reap_resources();
    for(;;) {
        for(int id=1;id<task_capacity();id++) {
            struct ArmProcess* p=process_at(id);
            if(id==task_current()||task_live(id)||(p&&(p->waiter||p->reserved)))continue;
            if(!p) {
                p=kernel_api_mem_alloc(sizeof(*p));if(!p)return -1;
                *p=(struct ArmProcess){0};
                if(task_set_data(id,TASK_DATA_PROCESS,p)){kernel_api_mem_free(p);return -1;}
            }
            p->reserved=1;return id;
        }
        if(task_reserve(task_capacity()))return -1;
    }
}
int arm_spawn(const char* path,const char* args,int background) {
    if(task_termination_requested(task_current())||next_pid==0x7fffffff)return -1;
    if(!path||!fat32_is_file(path)||desktop_start(DESKTOP_EXIT_PENDING)>0||!users_run_allowed(path,0))return -1;
    int id=reserve_process();if(id<0)return -1;
    struct ArmProcess* p=process_at(id);
    kernel_api_mem_free(p->stack);*p=(struct ArmProcess){0};p->reserved=1;
    if(copy(p->info.path,path,sizeof(p->info.path))||copy(p->info.args,args,sizeof(p->info.args)))goto failed;
    /* Loading can yield: the stable slot stays reserved throughout relocation. */
    if(kernel_api_load_app_image(path,&p->image,&p->entry))goto failed;
    if(task_termination_requested(task_current())||next_pid==0x7fffffff)goto failed;
    p->stack=kernel_api_mem_alloc(STACK_BYTES);if(!p->stack)goto failed;
    if(desktop_inherit(id,task_current()))goto failed;
    p->info.pid=next_pid+1;p->info.ppid=arm_pid();p->info.state=PROC_STATE_READY;p->info.is_background=background;
    /* The window manager is detached: it must not inherit an output capture,
       or term_exec_capture would wait for it until text mode returns. */
    int detached=0;
    {const char* wm="/SDOS/GUI/CORE/WM.BIN";usize i=0;while(path[i]&&path[i]==wm[i])i++;if(!path[i]&&!wm[i])detached=1;}
    {const char *s=APPBOX_SERVICE,*o=APPBOX_DETACHED;usize i=0,j=0;while(path[i]&&path[i]==s[i])i++;while(args&&args[j]&&args[j]==o[j])j++;
     if(!path[i]&&!s[i]&&args&&!args[j]&&!o[j]){detached=1;desktop_release(id);}}
    if(detached)p->info.ppid=0;
    p->capture=detached?0:process_at(task_current())->capture;
    if(task_create(id,p->stack,STACK_BYTES,process_entry))goto failed;
    next_pid=p->info.pid;p->reserved=0;return p->info.pid;
failed:
    desktop_release(id);
    kernel_api_mem_free(p->stack);kernel_api_mem_free(p->image);
    p->stack=p->image=0;p->capture=0;p->reserved=0;return -1;
}

static int find(int pid) {
    for(int id=1;id<task_capacity();id++)if(task_live(id)&&process_at(id)->info.pid==pid)return id;
    return -1;
}
int users_task_for_pid(int pid){return find(pid);}
int users_spawn_as(const char* path,const char* args,u32 uid) {
    u32 caller,groups;
    if(!users_identity(&caller,&groups)||!(groups&1U)||!users_uid_exists(uid))return -1;
    task_kernel_enter();
    int pid=arm_spawn(path,args,1),id=find(pid);
    if(pid>0&&(id<0||task_set_uid(id,uid))){(void)arm_kill(pid);pid=-1;}
    task_kernel_leave();
    return pid;
}
/* on: a task whose console and screen it uses instead of those of the caller. */
static int spawn_user(const char* path,const char* args,u32 uid,int on) {
    task_kernel_enter();
    int pid=arm_spawn(path,args,1),id=pid>0?find(pid):-1,bad=id<0;
    if(!bad) {
        if(on>=0){desktop_release(id);bad=desktop_inherit(id,on);process_at(id)->capture=process_at(on)->capture;}
        if(task_set_uid(id,uid))bad=1;
        if(bad)(void)arm_kill(pid);
    }
    task_kernel_leave();
    return bad?-1:pid;
}
int users_spawn_app(const char* path,const char* args,u32 auid) {return spawn_user(path,args,auid,-1);}
int users_spawn_on(const char* path,const char* args,u32 uid,int on) {return spawn_user(path,args,uid,on);}
int arm_run(const char* path,const char* args) {
    int pid=arm_spawn(path,args,0),id=find(pid);
    if(id<0)return -1;
    process_at(id)->waiter=task_current()+1;
    while(task_live(id) && process_at(id)->info.pid==pid)arm_api.yield();
    process_at(id)->waiter=0;
    return process_at(id)->info.pid==pid?process_at(id)->result:0;
}
int arm_process_list(usize index,struct ProcessInfo* out) {
    task_reap_resources();
    if(!out)return 0;
    for(int id=1;id<task_capacity();id++)if(task_live(id)) {
        if(index--==0){*out=process_at(id)->info;out->state=id==task_current()?PROC_STATE_RUNNING:PROC_STATE_READY;return 1;}
    }
    return 0;
}
int kernel_api_proc_usage(int pid,struct ProcessUsage* out,usize size) {
    if(!out||size<sizeof(*out))return -1;
    int id=find(pid);if(id<0)return -1;
    struct ProcessUsage usage={0};usage.pid=pid;usage.ticks_per_second=100;
    if(task_usage(id,&usage.cpu_ticks,&usage.scheduler_ticks,&usage.generation))return -1;
    kernel_api_owned_usage(pid,&usage);
    usage.stack_reserved_bytes=kernel_api_allocation_size(process_at(id)->stack);
    usage.image_reserved_bytes=kernel_api_allocation_size(process_at(id)->image);
    *out=usage;return 0;
}
int arm_kill(int pid) {
    int id=find(pid),capacity=task_capacity();if(id<0)return -1;
    u8* selected=kernel_api_mem_alloc((usize)capacity);if(!selected)return -1;
    for(int i=0;i<capacity;i++)selected[i]=0;
    selected[id]=1;
    for(int pass=0;pass<capacity;pass++){
        int changed=0;
        for(int i=1;i<capacity;i++)if(task_live(i)&&!selected[i])
            for(int j=1;j<capacity;j++)if(selected[j]&&process_at(i)->info.ppid==process_at(j)->info.pid){selected[i]=1;changed=1;break;}
        if(!changed)break;
    }
    for(int i=1;i<capacity;i++)if(selected[i]&&(!desktop_can_terminate(i)||!users_can_control(i))){
        kernel_api_mem_free(selected);return -1;
    }
    for(int i=1;i<capacity;i++)if(selected[i])task_request_terminate(i);
    kernel_api_mem_free(selected);return 0;
}

int task_terminate_ready(int id) {
    for(int i=1;i<task_capacity();i++)if(task_live(i)&&process_at(i)->info.ppid==process_at(id)->info.pid)return 0;
    return 1;
}
void task_terminate_cleanup(int id) {
    int pid=process_at(id)->info.pid;
    desktop_release(id);arm_input_release(pid);net_transport_release_owner(id);ipc_release_owner(id);kernel_api_lib_release_owner(pid);
    kernel_api_mem_release_owner(pid);
    kernel_api_mem_free(process_at(id)->image);process_at(id)->image=0;
    if(id!=task_current()){kernel_api_mem_free(process_at(id)->stack);process_at(id)->stack=0;}
    process_at(id)->result=-1;process_at(id)->info.state=PROC_STATE_EXITED;
}
int arm_console_attach(int pid) {int id=find(pid);return id<0||!users_can_control(id)?-1:desktop_console_attach(id);}
int arm_capturing(void){return process_at(task_current())->capture!=0;}
int arm_capture_char(char c) {
    struct Capture* cap=process_at(task_current())->capture;if(!cap)return 0;
    if(c&&cap->length+1<cap->capacity)cap->data[cap->length++]=c;
    cap->data[cap->length]=0;return 1;
}
int arm_capture(const char* command,char* data,usize capacity,usize* size) {
    if(!command||!data||capacity<2||!size)return -1;
    char args[PROC_ARGS_MAX]="-c ";
    if(copy(args+3,command,sizeof(args)-3))return -1;
    struct Capture cap={data,capacity,0};data[0]=0;*size=0;
    struct ArmProcess* p=process_at(task_current());struct Capture* old=p->capture;p->capture=&cap;
    int pid=arm_spawn("/SDOS/TERM/CORE/TERMINAL.BIN",args,1);p->capture=old;if(pid<0)return -1;
    for(;;) {
        int live=0;for(int i=1;i<task_capacity();i++)if(task_live(i)&&process_at(i)->capture==&cap)live=1;
        if(!live)break;arm_api.yield();
    }
    *size=cap.length;return 0;
}
