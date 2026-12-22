#include "pty.h"
#include "pty_api.h"
#include "task.h"
#include "users.h"
#include "../kernel_api/kernel_api.h"

#define PTY_MAX 64
#define OUT_SIZE 16384U          /* powers of two: positions wrap freely */
#define IN_SIZE 1024U
struct Pty {
    u32 id,flags,columns,rows;
    int owner,root,used,closed;
    u32 out_head,out_tail,in_head,in_tail;
    u8 color,escape,after_cr;
    char out[OUT_SIZE],in[IN_SIZE];
};
static struct Pty* ptys[PTY_MAX];
static u32 next_id;

static struct Pty* console(int task){return task>0?task_data(task,TASK_DATA_PTY):0;}
static struct Pty* current(void){return console(task_current());}

/* A closed console is freed once the last program that printed to it is gone. */
static void reap(void){
    for(int i=0;i<PTY_MAX;i++){
        struct Pty* p=ptys[i];if(!p||!p->closed)continue;
        int busy=0;
        for(int t=1;t<task_capacity()&&!busy;t++)busy=task_live(t)&&console(t)==p;
        if(!busy){ptys[i]=0;kernel_api_mem_free(p);}
    }
}
static struct Pty* find(u32 id){
    for(int i=0;i<PTY_MAX;i++)if(ptys[i]&&!ptys[i]->closed&&ptys[i]->id==id&&ptys[i]->owner==task_current())return ptys[i];
    return 0;
}
static void close_pty(struct Pty* p){
    p->closed=1;
    for(int t=1;t<task_capacity();t++)if(task_live(t)&&console(t)==p)task_request_terminate(t);
    reap();
}

/* ---- program side ---------------------------------------------------- */
static void emit(struct Pty* p,char c){
    /* The reader is slower: wait for it, unless one of the two is going away. */
    while(p->out_head-p->out_tail==OUT_SIZE){
        if(p->closed||task_termination_requested(task_current()))return;
        task_yield();
    }
    if(!p->closed)p->out[p->out_head++%OUT_SIZE]=c;
}
static void emit_text(struct Pty* p,const char* s){while(*s)emit(p,*s++);}
static void put(struct Pty* p,char c){
    if(p->flags&PTY_TERMINAL){
        if(c=='\n')emit(p,'\r');
        else if(c=='\b'){emit_text(p,"\b \b");return;}   /* the local console erases too */
    }
    emit(p,c);
}
int pty_active(void){return current()!=0;}
int pty_print(const char* s){struct Pty* p=current();if(!p)return 0;while(s&&*s)put(p,*s++);return 1;}
int pty_put_char(char c){struct Pty* p=current();if(!p)return 0;put(p,c);return 1;}
int pty_clear(void){
    struct Pty* p=current();if(!p)return 0;
    if(p->flags&PTY_TERMINAL)emit_text(p,"\033[2J\033[H");
    return 1;
}
int pty_set_color(u8 color){
    struct Pty* p=current();if(!p)return 0;
    if(p->color==color)return 1;
    p->color=color;
    if(!(p->flags&PTY_TERMINAL))return 1;
    static const char ansi[8]={'0','4','2','6','1','5','3','7'};
    if(color==7){emit_text(p,"\033[0m");return 1;}
    char s[]="\033[0;37;40m";
    s[5]=ansi[color&7];s[8]=ansi[(color>>4)&7];
    if(color&8)s[2]='1';
    emit_text(p,s);return 1;
}
int pty_get_color(void){struct Pty* p=current();return p?p->color:-1;}
int pty_read_key(void){
    struct Pty* p=current();if(!p)return -1;
    return p->in_tail==p->in_head?0:(u8)p->in[p->in_tail++%IN_SIZE];
}
void pty_inherit(int child,int parent){task_set_data(child,TASK_DATA_PTY,console(parent));}
int pty_same_console(int a,int b){return console(a)==console(b);}
void pty_release_owner(int task){
    task_set_data(task,TASK_DATA_PTY,0);
    for(int i=0;i<PTY_MAX;i++)if(ptys[i]&&!ptys[i]->closed&&ptys[i]->owner==task)close_pty(ptys[i]);
    reap();
}

/* ---- server side ----------------------------------------------------- */
/* Ctrl+C: the newest program in the console, never the shell itself. */
static void interrupt(struct Pty* p){
    struct ProcessInfo info;int newest=0;
    for(usize i=0;kernel_api_proc_list(i,&info)>0;i++){
        int t=users_task_for_pid(info.pid);
        if(t>0&&info.pid!=p->root&&info.pid>newest&&console(t)==p&&kernel_api_process_task(t)==t)newest=info.pid;
    }
    if(newest)task_request_terminate(users_task_for_pid(newest));
}
/* Returns the key a byte from the client stands for, 0 for none. */
static char translate(struct Pty* p,char c){
    if(p->escape==1&&(c=='['||c=='O')){p->escape=2;return 0;}
    if(p->escape==2){
        if(c<'@'||c>'~')return 0;                 /* parameters */
        p->escape=0;
        return c=='A'?KEY_UP:c=='B'?KEY_DOWN:c=='D'?KEY_LEFT:c=='C'?KEY_RIGHT:0;
    }
    p->escape=0;
    int after_cr=p->after_cr;p->after_cr=c=='\r';
    if(c=='\r')return '\n';
    if(c=='\n'&&after_cr)return 0;
    if(c==127)return '\b';
    if(c==3){p->in_tail=p->in_head;interrupt(p);return 0;}
    /* Control letters share codes with the arrow keys; keep only real keys. */
    return c=='\n'||c=='\b'||c=='\t'||c==27||(u8)c>=5?c:0;
}
static int spawn(struct Pty* p,struct PtyRequest* r){
    if(p->root||!r->path||!*r->path)return PTY_INVALID;
    int id=task_current();void* previous=task_data(id,TASK_DATA_PTY);
    if(task_set_data(id,TASK_DATA_PTY,p))return PTY_LIMIT;
    int pid=kernel_api_proc_spawn(r->path,r->args?r->args:"",1);
    task_set_data(id,TASK_DATA_PTY,previous);
    if(pid<=0)return PTY_LIMIT;
    p->root=r->pid=pid;return PTY_OK;
}
int pty_control(u32 op,void* data,usize size){
    struct PtyRequest* r=data;
    if(!r||size!=sizeof(*r)||r->size!=sizeof(*r))return PTY_INVALID;
    if(op==PTY_OPEN){
        reap();
        for(int i=0;i<PTY_MAX;i++)if(!ptys[i]){
            struct Pty* p=kernel_api_mem_alloc(sizeof(*p));if(!p)return PTY_LIMIT;
            for(usize n=0;n<sizeof(*p);n++)((u8*)p)[n]=0;
            if(!++next_id)next_id=1;
            p->id=r->id=next_id;p->owner=task_current();p->flags=r->flags;p->color=7;
            p->columns=r->columns;p->rows=r->rows;ptys[i]=p;return PTY_OK;
        }
        return PTY_LIMIT;
    }
    struct Pty* p=find(r->id);if(!p)return PTY_INVALID;
    if(op==PTY_SPAWN)return spawn(p,r);
    if(op==PTY_RESIZE){p->columns=r->columns;p->rows=r->rows;return PTY_OK;}
    if(op==PTY_CLOSE){close_pty(p);return PTY_OK;}
    if((op!=PTY_READ&&op!=PTY_WRITE)||(r->length&&!r->data))return PTY_INVALID;
    r->transferred=0;
    if(op==PTY_READ){
        /* Look first: what the program printed before ending is then in out. */
        int ended=p->root&&users_task_for_pid(p->root)<0;
        while(r->transferred<r->length&&p->out_tail!=p->out_head)
            ((char*)r->data)[r->transferred++]=p->out[p->out_tail++%OUT_SIZE];
        return r->transferred?PTY_OK:ended?PTY_ENDED:PTY_PENDING;
    }
    while(r->transferred<r->length&&p->in_head-p->in_tail<IN_SIZE){
        char c=((const char*)r->data)[r->transferred++];
        if(p->flags&PTY_TERMINAL){
            /* A lone ESC is the key; one followed by [ or O starts a sequence. */
            if(c==27&&r->transferred<r->length){p->escape=1;continue;}
            c=translate(p,c);if(!c)continue;
        }
        p->in[p->in_head++%IN_SIZE]=c;
    }
    return PTY_OK;
}
