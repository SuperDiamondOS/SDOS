#include "task.h"
#include "cpus.h"
#if defined(SDOS_X86_64) && !defined(SDOS_TASK_HOST_TEST)
#define SDOS_CPUS
#endif
struct Task {
    usize sp;
    int live;
    volatile u32 kernel_depth;
    volatile int preempt_pending;
    u32 interrupt_depth;
    int termination_point;
    int parked;             /* in task_park(): inside an API call, but uses nothing */
    int terminate_requested;
    u32 cpu_ticks, generation;
    u32 uid,parent_generation;
    int parent;
    u32 fs_internal_depth;
    const char* kernel_call_name;
    u32 kernel_call_started, kernel_call_cpu, kernel_run_cpu, kernel_max_run;
    u32 call_begun, call_admitted;
    void* data[TASK_DATA_COUNT];
    usize tls;
    /* busy: computes without ever waiting. See pick(). */
    int busy, waiting, woken, wait_limited, wait_result;
    u32 round, wait_space, wait_until;
    usize wait_key;
    int cpu;                /* the processor it runs on + 1; 0: none */
    int light;              /* it only looked for something to do and went on waiting: see pick() */
    int user;               /* its program runs in ring 3: see pick() */
    u8 fx[512] __attribute__((aligned(16)));
};
struct TaskBlock {
    struct TaskBlock* next;
    void* allocation;
    struct Task tasks[TASK_BOOT_CAPACITY];
};
static struct TaskBlock seed;
static void load_tls(usize base) {
#if defined(SDOS_X86_64) && !defined(SDOS_TASK_HOST_TEST)
    __asm__ volatile("wrmsr"::"c"(0xc0000100U),"a"((u32)base),"d"((u32)(base>>32)));
#else
    (void)base;
#endif
}
/* One for each processor. cpu is the one in the kernel: it holds the lock, and everything
   here is only touched with the lock, except what is volatile. */
enum { CPU_KERNEL, CPU_USER, CPU_WAITS, CPU_SLEEPS, CPU_STOPPED };
struct Cpu {
    int task;                       /* below 0: nothing to do, see IDLE */
    volatile u32 state, tables;     /* tables: which change of the page tables it knows */
    volatile int woken;
    u32 missed, began, busy_began, part;
    int last_busy, left, sleeping;
    usize tls;
    void* view;
    struct Task idle;
};
#ifdef SDOS_CPUS
static struct Cpu cpus[CPUS_MAX];
#else
static struct Cpu cpus[1];
#endif
static struct Cpu* cpu=&cpus[0];
static volatile int cpu_count=1;
#define IDLE(index) (-2-(int)(index))
#define current (cpu->task)
#define run_since (cpu->began)
#define busy_since (cpu->busy_began)
#define busy_last (cpu->last_busy)
#define slice (cpu->left)
#define idling (cpu->sleeping)
static struct TaskBlock* last_block=&seed;
static int capacity=TASK_BOOT_CAPACITY;
static struct Task* task_at(int id) {
    if(id<-1&&id>=IDLE(cpu_count-1))return &cpus[-2-id].idle;
    if(id<0||id>=capacity)return 0;
    struct TaskBlock* block=&seed;
    while(id>=TASK_BOOT_CAPACITY){block=block->next;id-=TASK_BOOT_CAPACITY;}
    return &block->tasks[id];
}
#define TASK(id) (*task_at(id))
extern void* kernel_api_mem_alloc(usize) __attribute__((weak));
extern void kernel_api_mem_free(void*) __attribute__((weak));
__attribute__((weak)) void* task_alloc(usize size) {
    return kernel_api_mem_alloc?kernel_api_mem_alloc(size):0;
}
__attribute__((weak)) void task_free(void* allocation) {
    if(kernel_api_mem_free)kernel_api_mem_free(allocation);
}
int task_capacity(void){return capacity;}
void* task_data(int id,unsigned key) {
    struct Task* task=task_at(id);
    return task&&key<TASK_DATA_COUNT?task->data[key]:0;
}
int task_set_data(int id,unsigned key,void* data) {
    struct Task* task=task_at(id);
    if(!task||key>=TASK_DATA_COUNT)return -1;
    task->data[key]=data;return 0;
}
static int initialized;
static volatile u32 ticks, preemptions;
/* Time in ms; when the task that runs now began; the next end of a task_wait(). */
static volatile u32 millis;
static u32 tick_part, next_due, sched_round;
static int due_set, wake_wanted;
static int first_wanted;    /* a task that only processor 0 takes is ready */
static int terminate_wanted, reap_wanted;
enum { SLICE_MS = 10, QUICK_MS = 2, HANDOFF_MS = 4 };
static int preemption_enabled;
extern u32 media_wait_mask(void) __attribute__((weak));
extern int media_wait_due(u32) __attribute__((weak));
extern int media_wait_storage_busy(void) __attribute__((weak));
extern void media_wait_step(u32) __attribute__((weak));
extern void media_wait_idle(void) __attribute__((weak));
static int media_supervising;
/* The task whose storage call waits for the drive right now; task 0 never does. */
static volatile int storage_owner;
/* Who waited last, and how many tasks wait for it to finish. */
static int storage_last,storage_waiters;
/* A program that writes a lot (a download) would keep a slow drive busy all the time. After a
   call of STORAGE_LONG_MS or more that others had to wait for, writes to files rest
   STORAGE_REST times as long, so that reading and everything on the screen goes on. */
enum { STORAGE_LONG_MS = 200, STORAGE_REST = 2, STORAGE_REST_MAX_MS = 4000, STORAGE_WRITE_LATEST_MS = 12000 };
static u32 storage_rest_until,storage_rests;
/* The task whose work somebody waits for (an installation): it rests only until nobody else
   used a drive for STORAGE_QUIET_MS. */
enum { STORAGE_QUIET_MS = 150 };
static int storage_eager; static u32 storage_used;
void task_storage_eager(int on) {if(on)storage_eager=current;else if(storage_eager==current)storage_eager=0;}
static u32 missing_media(void){return media_wait_mask?media_wait_mask():0;}
static struct KernelCallInfo kernel_calls={.resolution_ms=10};
/* The last kernel calls that took SLOW_CALL_MS or more, to find out over the remote debugger
   (PEEK) what a program waits for. gate: of that, before storage_gate() let it in. */
enum { SLOW_CALLS = 256, SLOW_CALL_MS = 50 };
struct SlowCall { const char* name; u32 task, end, whole, gate; };
struct SlowCall task_slow_calls[SLOW_CALLS]; volatile u32 task_slow_count;
static int same_name(const char* a,const char* b) {while(*a&&*a==*b){a++;b++;}return *a==*b;}
static void note_slow_call(const struct Task* task,const char* name) {
    u32 whole=millis-task->call_begun;
    if(whole<SLOW_CALL_MS||same_name(name,"thread_wait")||same_name(name,"yield")||same_name(name,"ipc_control"))return;
    task_slow_calls[task_slow_count%SLOW_CALLS]=(struct SlowCall){name,(u32)current,millis,whole,task->call_admitted-task->call_begun};
    task_slow_count++;
}

static void kernel_run_checkpoint(struct Task* task) {
    if(!task->kernel_call_name)return;
    u32 run=task->cpu_ticks-task->kernel_run_cpu;
    if(run>task->kernel_max_run)task->kernel_max_run=run;
    task->kernel_run_cpu=task->cpu_ticks;
}
static void kernel_call_complete(struct Task* task) {
    if(!task->kernel_call_name)return;
    note_slow_call(task,task->kernel_call_name);
    if(storage_last==current&&storage_waiters) {
        u32 own=millis-task->call_admitted;
        if(own>=STORAGE_LONG_MS) {
            own=own>STORAGE_REST_MAX_MS/STORAGE_REST?STORAGE_REST_MAX_MS:own*STORAGE_REST;
            storage_rest_until=millis+own;storage_rests=1;
        }
    }
    kernel_run_checkpoint(task);
    kernel_calls.samples++;
    if(task->kernel_max_run>=KERNEL_CALL_SLOW_TICKS) {
        struct KernelCallSample sample={.task=(u32)current,.generation=task->generation,
            .completed_ms=ticks*10U,.elapsed_ms=(ticks-task->kernel_call_started)*10U,
            .cpu_ms=(task->cpu_ticks-task->kernel_call_cpu)*10U,.max_run_ms=task->kernel_max_run*10U};
        unsigned i=0;
        for(;task->kernel_call_name[i]&&i+1<sizeof(sample.name);i++)sample.name[i]=task->kernel_call_name[i];
        sample.name[i]=0;
        kernel_calls.slow_samples++;kernel_calls.last=sample;
        if(sample.max_run_ms>kernel_calls.worst.max_run_ms)kernel_calls.worst=sample;
    }
    task->kernel_call_name=0;
}

static usize irq_save(void) {
#ifdef SDOS_TASK_HOST_TEST
    return 0;
#elif defined(SDOS_ARM32)
    usize flags; __asm__ volatile("mrs %0,cpsr; cpsid i":"=r"(flags)::"memory"); return flags;
#elif defined(SDOS_X86_64)
    usize flags; __asm__ volatile("pushfq; pop %0; cli":"=r"(flags)::"memory"); return flags;
#else
    usize flags; __asm__ volatile("pushfl; pop %0; cli":"=r"(flags)::"memory"); return flags;
#endif
}
static void irq_restore(usize flags) {
#ifdef SDOS_TASK_HOST_TEST
    (void)flags;
#elif defined(SDOS_ARM32)
    __asm__ volatile("msr cpsr_c,%0"::"r"(flags):"memory","cc");
#elif defined(SDOS_X86_64)
    __asm__ volatile("push %0; popfq"::"r"(flags):"memory","cc");
#else
    __asm__ volatile("push %0; popfl"::"r"(flags):"memory","cc");
#endif
}
static int irq_enabled(void) {
#ifdef SDOS_TASK_HOST_TEST
    return 1;
#elif defined(SDOS_ARM32)
    usize flags;__asm__ volatile("mrs %0,cpsr":"=r"(flags));return !(flags&128U);
#elif defined(SDOS_X86_64)
    usize flags;__asm__ volatile("pushfq; pop %0":"=r"(flags));return !!(flags&512U);
#else
    usize flags;__asm__ volatile("pushfl; pop %0":"=r"(flags));return !!(flags&512U);
#endif
}
int task_media_quiescent(void) {
    if(!initialized||current||TASK(0).interrupt_depth||TASK(0).kernel_depth!=1||
       TASK(0).kernel_call_name||TASK(0).fs_internal_depth||!irq_enabled())return 0;
    if(media_wait_storage_busy&&media_wait_storage_busy())return 0;
    for(int id=1;id<task_capacity();id++)if(TASK(id).live&&
        (TASK(id).fs_internal_depth||(TASK(id).kernel_depth&&!TASK(id).termination_point&&!TASK(id).parked)))return 0;
    return 1;
}
static void supervise_media(void) {
    if(media_supervising||current||!preemption_enabled||!media_wait_step||!media_wait_due||
       !media_wait_due(ticks)||!task_media_quiescent())return;
    media_supervising=1;
    do {
        if(!task_media_quiescent())break;
        media_wait_step(ticks);
        if(!missing_media())break;
        /* Recursive yields from recovery cannot reenter polling or run apps. */
        task_yield();
        if(missing_media()&&media_wait_idle&&task_media_quiescent())media_wait_idle();
    }while(1); /* Restore scanout before admitting apps, even after an external clear. */
    media_supervising=0;
}

int task_reserve(int id) {
    if(id<0||id==0x7fffffff)return -1;
    usize flags=irq_save();
    if(id<capacity){irq_restore(flags);return 0;}
    static int growing;
    if(growing){irq_restore(flags);return -1;}
    growing=1;
    struct TaskBlock* first=0;
    struct TaskBlock* tail=0;
    int next_capacity=capacity;
    while(id>=next_capacity) {
        void* allocation=task_alloc(sizeof(struct TaskBlock)+15U);
        if(!allocation) {
            while(first){struct TaskBlock* next=first->next;task_free(first->allocation);first=next;}
            growing=0;irq_restore(flags);return -1;
        }
        struct TaskBlock* block=(struct TaskBlock*)(((usize)allocation+15U)&~(usize)15U);
        u8* bytes=(u8*)block;for(usize i=0;i<sizeof(*block);i++)bytes[i]=0;
        block->allocation=allocation;
        if(tail)tail->next=block;else first=block;
        tail=block;
        int step=0x7fffffff-next_capacity;
        if(step>TASK_BOOT_CAPACITY)step=TASK_BOOT_CAPACITY;
        next_capacity+=step;
    }
    /* Publish only a complete chain; allocation failure leaves capacity intact. */
    last_block->next=first;last_block=tail;capacity=next_capacity;
    growing=0;irq_restore(flags);return 0;
}

#ifdef SDOS_ARM32
extern void switch_stack(usize* old,usize next);
extern void task_arch_begin(void);
#else
__attribute__((naked,noinline)) static void switch_stack(usize* old, usize next) {
    (void)old; (void)next;
#ifdef SDOS_X86_64
    __asm__ volatile("pushfq; push %rbp; push %rbx; push %r12; push %r13; push %r14; push %r15;"
                     "mov %rsp,(%rdi); mov %rsi,%rsp;"
                     "pop %r15; pop %r14; pop %r13; pop %r12; pop %rbx; pop %rbp; popfq; ret");
#else
    __asm__ volatile("pushfl; push %ebp; push %ebx; push %esi; push %edi;"
                     "mov 24(%esp),%eax; mov 28(%esp),%edx; mov %esp,(%eax); mov %edx,%esp;"
                     "pop %edi; pop %esi; pop %ebx; pop %ebp; popfl; ret");
#endif
}
#endif
static void init(void) {
    if (initialized) return;
    TASK(0).live=1;
    TASK(0).cpu=1;
    TASK(0).kernel_depth=1;
    TASK(0).uid=1; /* The existing boot session starts as root. */
    initialized=1;
}
/* Another processor without work looks for some. 0: there is none. */
static int kick(void) {
#ifdef SDOS_CPUS
    for(int i=1;i<cpu_count;i++)if(cpus[i].state==CPU_SLEEPS&&!cpus[i].woken) {
        cpus[i].woken=1;__sync_synchronize();
        cpus_send((unsigned)i,CPU_WAKE);return 1;
    }
#endif
    return 0;
}
/* Task t is ready: another processor takes it, or this one soon. */
static void wake_for(const struct Task* t) {
    if(t->user&&!t->light&&kick())return;
    wake_wanted=1;
#ifdef SDOS_CPUS
    if(cpu_count==1||(t->user&&!t->light))return;
    first_wanted=1;
    if(cpus[0].state==CPU_SLEEPS&&!cpus[0].woken){cpus[0].woken=1;__sync_synchronize();cpus_send(0,CPU_WAKE);}
#endif
}
int task_create(int id,void* stack,usize size,void (*entry)(void)) {
    init();
    if(id<=0 || !stack || !entry || size<16384 || (usize)stack>~(usize)0-size) return -1;
    if(task_reserve(id)||TASK(id).live)return -1;
    usize* sp=(usize*)(((usize)stack+size)&~(usize)15);
#ifdef SDOS_ARM32
    /* r4-r11, alignment slot r12, return PC. Soft-float has no VFP state. */
    sp-=10;
    for(int i=0;i<10;i++)sp[i]=0;
    sp[0]=(usize)entry;sp[9]=(usize)task_arch_begin;
#else
    *--sp=(usize)task_finish;
    *--sp=(usize)entry;
    *--sp=preemption_enabled?0x202:2;
#ifdef SDOS_X86_64
    for(int i=0;i<6;i++) *--sp=0;
#else
    for(int i=0;i<4;i++) *--sp=0;
#endif
#endif
    TASK(id).sp=(usize)sp;
    TASK(id).kernel_depth=1;
    TASK(id).preempt_pending=0;
    TASK(id).interrupt_depth=0;
    TASK(id).termination_point=0;
    TASK(id).parked=0;
    TASK(id).terminate_requested=0;
    TASK(id).cpu_ticks=0;
    TASK(id).kernel_call_name=0;
    TASK(id).fs_internal_depth=0;
    TASK(id).tls=0;
    TASK(id).busy=TASK(id).waiting=TASK(id).woken=0;
    TASK(id).cpu=TASK(id).light=TASK(id).user=0;
    TASK(id).round=sched_round-1;
    TASK(id).uid=TASK(current).uid;
    TASK(id).parent=current;
    TASK(id).parent_generation=TASK(current).generation;
    if(++TASK(id).generation==0)TASK(id).generation=1;
#ifndef SDOS_ARM32
    __asm__ volatile("fxsave %0":"=m"(TASK(id).fx));
#endif
    TASK(id).live=1;
    if(cpu_count>1)wake_for(task_at(id));
    return 0;
}
int task_current(void) { return current; }
usize task_set_tls(usize base) {
    usize flags=irq_save(),old=TASK(current).tls;
    TASK(current).tls=base;cpu->tls=base;load_tls(base);
    irq_restore(flags);return old;
}
u32 task_uid(int id){init();return id>=0&&id<task_capacity()?TASK(id).uid:0xffffffffU;}
int task_set_uid(int id,u32 uid){init();if(!task_live(id))return -1;TASK(id).uid=uid;return 0;}
int task_parent(int id){
    if(!task_live(id)||id==0)return -1;
    int p=TASK(id).parent;
    return task_live(p)&&TASK(p).generation==TASK(id).parent_generation?p:-1;
}
int task_live(int id) { init();return id>=0 && id<task_capacity() && TASK(id).live; }
/* Only explicit app yield calls are cancellable inside an API. An I/O call
   that internally yields may still own DMA buffers or a library reference. */
void task_termination_point(int enabled) {TASK(current).termination_point=enabled && TASK(current).kernel_depth==1;}
int task_can_terminate(int id) {
    return id>0 && id<task_capacity() && id!=current && TASK(id).live && !TASK(id).cpu &&
        (!TASK(id).kernel_depth || TASK(id).termination_point);
}
int task_request_terminate(int id) {
    if(id<=0||id>=task_capacity()||!TASK(id).live)return -1;
    TASK(id).terminate_requested=1;terminate_wanted=1;return 0;
}
int task_termination_requested(int id) {
    return id>0&&id<task_capacity()&&TASK(id).live&&TASK(id).terminate_requested;
}
__attribute__((weak)) int task_terminate_ready(int id){(void)id;return 1;}
__attribute__((weak)) void task_terminate_cleanup(int id){(void)id;}
__attribute__((weak)) void task_reap_resources(void){}
static void reap_cancelled(void) {
    static int reaping;
    if(reaping||!terminate_wanted)return;
    reaping=1;
    /* Children finish first: parent stacks can contain capture/I/O state they
       still reference. Busy API calls are allowed to unwind, never torn down. */
    for(int pass=0;pass<task_capacity();pass++) {
        int changed=0;
        for(int id=1;id<task_capacity();id++)if(task_termination_requested(id)&&
            task_can_terminate(id)&&task_terminate_ready(id)) {
            TASK(id).live=0;TASK(id).terminate_requested=0;reap_wanted=1;
            task_terminate_cleanup(id);changed=1;
        }
        if(!changed)break;
    }
    terminate_wanted=0;
    for(int id=1;id<task_capacity();id++)if(task_termination_requested(id)){terminate_wanted=1;break;}
    reaping=0;
    if(task_termination_requested(current)&&
       (!TASK(current).kernel_depth||TASK(current).termination_point)&&task_terminate_ready(current)) {
        TASK(current).terminate_requested=0;
        task_terminate_cleanup(current);
        task_finish();
    }
}
void task_remove(int id) { if(id>0 && id<task_capacity() && id!=current){TASK(id).live=0;reap_wanted=1;} }
/* Which task runs next, or -1: all of them sleep. Tasks that soon wait again (input,
   sound, windows, most threads) are quick and each get one turn between two slices of
   the busy ones, so many computing threads do not delay them. A task becomes busy
   after QUICK_MS without a pause, and quick again when it waits or yields.

   With several processors, each one takes what no other runs. Only ring 3 code runs at the
   same time as other code, so programs in ring 0 stay on processor 0: elsewhere they would
   only wait for each other. Light tasks (programs that look again and again whether there
   is something to do) stay there too, or they would keep all others awake. */
static int pick(void) {
    int others=0,first=cpu==&cpus[0],kicked=0;
    int quick=-1,quick_first=-1,any=-1,any_first=-1,busy=-1,busy_first=-1,resume=0,id=0;
    int handoff=(u32)(millis-busy_since)<HANDOFF_MS;
    due_set=wake_wanted=0;
    if(first)first_wanted=0;
    for(struct TaskBlock* block=&seed;block;block=block->next)for(int i=0;i<TASK_BOOT_CAPACITY&&id<capacity;i++,id++) {
        struct Task* t=&block->tasks[i];
        if(!t->live||(t->cpu&&id!=current))continue;
        if(t->waiting) {
            if(!t->wait_limited)continue;
            if((int)(millis-t->wait_until)<0) {
                if(!due_set||(int)(t->wait_until-next_due)<0){next_due=t->wait_until;due_set=1;}
                continue;
            }
            t->waiting=0;
        }
        if(!t->user||t->light){if(!first){first_wanted=1;continue;}}
        else others++;
        if(t->busy) {
            if(busy_first<0)busy_first=id;
            if(busy<0&&id>busy_last)busy=id;
            if(id==busy_last)resume=1;
            continue;
        }
        if(any_first<0)any_first=id;
        if(any<0&&id>current)any=id;
        if(t->round!=sched_round||(t->woken&&handoff)) {
            if(quick_first<0)quick_first=id;
            if(quick<0&&id>current)quick=id;
        }
    }
    int next=quick>=0?quick:quick_first;
    if(next<0) {
        sched_round++;
        if(busy_first>=0) {
            if(resume&&slice>0)next=busy_last;
            else {next=busy>=0?busy:busy_first;slice=SLICE_MS;}
            busy_last=next;
        } else next=any>=0?any:any_first;
    }
    if(next>=0&&TASK(next).user&&!TASK(next).light)others--;
    while(others-->0&&!kicked)kicked=!kick();
    if(next>=0){TASK(next).round=sched_round;TASK(next).woken=0;}
    return next;
}
/* Nothing to do until the next timer interrupt. */
static void idle(void) {
#if defined(SDOS_TASK_HOST_TEST)
    millis++;
#elif defined(SDOS_ARM32)
    __asm__ volatile("cpsie i; nop; nop; cpsid i":::"memory","cc");
#else
    __asm__ volatile("sti; hlt; cli":::"memory","cc");
#endif
}
static void reschedule(int preempted);
#ifdef SDOS_CPUS
#include "paging.h"
/* ---- several processors -------------------------------------------------- */
/* The lock: whoever comes first gets it first. */
static volatile u32 lock_next,lock_now;
static volatile u32 tables_changed;
static struct Cpu* last_cpu=&cpus[0];       /* who was in the kernel before */
static int parking;
int cpus_count(void) {return cpu_count;}
/* Interrupts are off. This processor is the one in the kernel now. */
static void lock_taken(struct Cpu* me) {
    me->state=CPU_KERNEL;cpu=me;
    if(me->tables!=tables_changed){me->tables=tables_changed;cpus_reload_tables();}
    if(last_cpu==me)return;
    last_cpu=me;
    paging_view_assume(me->view);
    task_select(me->task);
}
static void lock_get(struct Cpu* me) {
    u32 ticket=__sync_fetch_and_add(&lock_next,1U);
    /* Interrupts while it waits: processor 0 counts the time. */
    if(lock_now!=ticket) {
        __asm__ volatile("sti");
        while(lock_now!=ticket)__asm__ volatile("pause");
        __asm__ volatile("cli");
    }
    __sync_synchronize();
    lock_taken(me);
}
static int lock_try(struct Cpu* me) {
    u32 now=lock_now;
    if(!__sync_bool_compare_and_swap(&lock_next,now,now+1U))return 0;
    lock_taken(me);return 1;
}
static void lock_leave(u32 state) {
    cpu->view=paging_view_loaded();
    cpu->state=state;
    __sync_synchronize();
    lock_now++;
}
void cpus_enter(void) {
    if(cpu_count==1)return;
    struct Cpu* me=&cpus[cpus_index()];
    me->state=CPU_WAITS;lock_get(me);
}
void cpus_leave(void) {if(cpu_count>1){TASK(current).user=1;lock_leave(CPU_USER);}}
/* Where another task could run anyway, another processor may come in too. Interrupts are off. */
static void lock_offer(void) {
    if(cpu_count==1||lock_next==lock_now+1U||!TASK(current).live)return;
    struct Cpu* me=cpu;
    lock_leave(CPU_WAITS);lock_get(me);
}
void cpus_flush(int users) {
    if(cpu_count==1)return;
    u32 wanted=++tables_changed;
    cpu->tables=wanted;__sync_synchronize();
    if(!users)return;
    for(int i=0;i<cpu_count;i++)if(cpus[i].state==CPU_USER)cpus_send((unsigned)i,CPU_FLUSH);
    for(int i=0;i<cpu_count;i++)while(cpus[i].state==CPU_USER&&cpus[i].tables!=wanted)__asm__ volatile("pause");
}
void cpus_end_of_interrupt(void);
void cpus_flush_now(void) {
    struct Cpu* me=&cpus[cpus_index()];
    u32 wanted=tables_changed;
    __sync_synchronize();cpus_reload_tables();me->tables=wanted;
    cpus_end_of_interrupt();
}
#else
#define lock_offer() ((void)0)
int cpus_count(void) {return 1;}
#endif
void task_yield(void) {reschedule(0);}
int task_wait(usize key,u32 space,u32 ms) {
    usize flags=irq_save();
    init();
    struct Task* task=task_at(current);
    if(!preemption_enabled){irq_restore(flags);task_yield();return 1;}
    task->wait_key=key;task->wait_space=space;task->wait_limited=ms!=0xffffffffU;
    task->wait_until=millis+(ms>0x7fffffffU?0x7fffffffU:ms);task->wait_result=1;task->waiting=1;
    reschedule(0);
    int result=task->wait_result;   /* task_wake() makes it 0 */
    task->waiting=0;irq_restore(flags);
    return result;
}
/* A round of waiting for something that no storage call is needed for: the end of a program,
   a key. Such a call may last for hours. It must not count as one that is being finished
   while a lost drive is waited for, or the search for the drive would never begin. */
void task_park(u32 ms) {
    init();
    struct Task* task=task_at(current);
    int idle_call=current&&task->kernel_depth==1&&!task->fs_internal_depth&&storage_owner!=current&&
        !(media_wait_storage_busy&&media_wait_storage_busy());
    task->parked=idle_call;
    (void)task_wait(0,0,ms);
    task->parked=0;
}
int task_wake(usize key,u32 space,int count) {
    int found=0,id=0;
    if(!key||count<=0)return 0;
    usize flags=irq_save();
    for(struct TaskBlock* block=&seed;block&&found<count;block=block->next)
        for(int i=0;i<TASK_BOOT_CAPACITY&&id<capacity&&found<count;i++,id++) {
            struct Task* t=&block->tasks[i];
            if(!t->live||!t->waiting||t->wait_key!=key||t->wait_space!=space)continue;
            t->waiting=0;t->wait_result=0;t->woken=1;t->light=0;wake_for(t);
            found++;
        }
    irq_restore(flags);return found;
}
/* Calls that never use files, drives or what a storage call may have changed halfway. */
static int storage_free(const char* name) {
    static const char* const names[]={"yield","thread_wait","thread_wake","thread_set_tls","thread_set_fault_handler","thread_set_syscall_handler",
        "uptime_ms","mem_alloc","mem_realloc","mem_free","mem_protect","proc_getpid","mouse_get_state","keyboard_read_event",
        "keyboard_get_state","keyboard_capture","read_char_nonblock","audio_write","audio_poll","audio_buffered_frames","audio_writable_frames",
        "video_get_info","window_present","desktop_control","print","put_char",
        /* The clock, the name of the own folder, and the network: programs call these with their
           own locks held, so that one of them waiting here stops all threads of the program.
           proc_list and system_usage tidy up after ended programs only while no storage call
           waits (task_storage_busy). */
        "rtc_get_time","cwd_get","net_transport","net_poll","proc_list","system_usage","mem_give",
        "mem_reserve","mem_release","mem_alias","mem_present","mem_window",
        /* Waits by itself when it has to write. */
        "fs_lazy_writes","env_control","ipc_control"};
    for(unsigned i=0;i<sizeof(names)/sizeof(*names);i++) {
        const char* a=names[i];const char* b=name;
        while(*a&&*a==*b){a++;b++;}
        if(*a==*b)return 1;
    }
    return 0;
}
int task_storage_busy(void) {return storage_owner!=0;}
u32 task_storage_pause(void) {
    struct Task* task=task_at(current);
    /* Depth 1: the storage call itself. Deeper ones (shutdown) let nobody else run. */
    if(!preemption_enabled||!current||task->kernel_depth!=1||!task->kernel_call_name||task->termination_point||
       task->interrupt_depth||storage_owner||media_supervising||missing_media()||!irq_enabled())return 0;
    u32 begin=millis;
    storage_owner=storage_last=current;(void)task_wait(0,0,1);storage_owner=0;
    return millis!=begin?millis-begin:1;
}
void task_storage_enter(void) {
    if(!storage_owner||storage_owner==current)return;
    storage_waiters++;
    while(storage_owner&&storage_owner!=current)(void)task_wait(0,0,1);
    storage_waiters--;
}
/* At the start of an API call. A task that keeps using a slow drive lets those that
   wait for it go first. */
static int storage_resting(void) {
    if(storage_rests&&(int)(millis-storage_rest_until)>=0)storage_rests=0;
    return storage_rests;
}
static void storage_gate(const char* name) {
    if(storage_rests&&storage_eager&&storage_eager!=current&&!storage_free(name))storage_used=millis;
    if(storage_resting()&&(same_name(name,"fs_write_area")||same_name(name,"fs_append_file")||same_name(name,"fs_write_file"))) {
        u32 begin=millis;
        do {(void)task_wait(0,0,5);task_storage_enter();}
        while(storage_resting()&&millis-begin<STORAGE_WRITE_LATEST_MS&&
              (storage_eager!=current||storage_waiters||millis-begin<STORAGE_QUIET_MS||millis-storage_used<STORAGE_QUIET_MS));
    }
    if((!storage_owner&&(!storage_waiters||storage_last!=current))||storage_free(name))return;
    /* kernel_depth is set: a waiting task is not ended, and nobody else can run between
       the last look at storage_owner and the call. */
    if(!storage_owner){storage_last=0;(void)task_wait(0,0,2);}
    task_storage_enter();
}
static void switch_to(int next);
#ifdef SDOS_CPUS
/* Without work. On a stack of its own: the task that ran before may go on elsewhere. */
static void idle_loop(void) {
    for(;;) {
        struct Cpu* me=cpu;
        int next=-1;
        if(!(parking&&me!=&cpus[0])) {
            if(!missing_media()&&!media_supervising)next=pick();
            else if(me==&cpus[0])for(int id=0;id<capacity&&next<0;id++)
                if(TASK(id).live&&!TASK(id).cpu&&(!id||(TASK(id).kernel_depth&&!TASK(id).termination_point&&!TASK(id).parked)))next=id;
        }
        if(next>=0){switch_to(next);continue;}
        me->woken=0;idling=1;
        lock_leave(CPU_SLEEPS);
        /* A message from before this moment ends the hlt at once. */
        __asm__ volatile("sti; hlt; cli":::"memory","cc");
        me->state=CPU_WAITS;
        lock_get(me);
        idling=0;
    }
}
static u8 idle_stack[16384] __attribute__((aligned(16)));       /* of processor 0 */
void cpus_run(unsigned index) {
    struct Cpu* me=&cpus[index];
    me->task=IDLE(index);me->state=CPU_WAITS;
    while(cpu_count<=(int)index)__asm__ volatile("pause");
    lock_get(me);
    idle_loop();
    for(;;);
}
void cpus_park(void) {
    if(cpu_count==1)return;
    /* Not preempted: kernel_depth is set here. To processor 0 by leaving this one. */
    parking=1;
    for(;;) {
        int busy=cpu!=&cpus[0];
        for(int i=1;i<cpu_count;i++)if(cpus[i].task>=0)busy=1;
        if(!busy)break;
        (void)task_wait(0,0,1);
    }
    cpus_halt_others();
    for(int i=1;i<cpu_count;i++)cpus[i].state=CPU_STOPPED;
    cpu_count=1;
}
#endif
static void reschedule(int preempted) {
    supervise_media();
    usize flags=irq_save();
    init();
    TASK(current).light=!preempted&&!TASK(current).waiting&&(u32)(millis-run_since)<1U;
    lock_offer();
    TASK(current).preempt_pending=0;
    u32 paused=missing_media()||media_supervising;
    TASK(current).busy=preempted;
    /* Ending a program closes its files and libraries: not in the middle of a storage call. */
    if(!paused&&!storage_owner){reap_cancelled();if(reap_wanted)task_reap_resources();}
    int next=current;
    int candidate=current;
    if(!paused) {
#ifdef SDOS_CPUS
        if(cpu_count>1)next=parking&&cpu!=&cpus[0]?-1:pick();
        else
#endif
        while((next=pick())<0){idling=1;idle();idling=0;}
    }
    else for(int i=0;i<task_capacity();i++) {
        candidate=candidate+1==task_capacity()?0:candidate+1;
        if((TASK(candidate).cpu&&candidate!=current)||(!candidate&&cpu!=&cpus[0]))continue;
        if(TASK(candidate).live&&(!paused||!candidate||
           (TASK(candidate).kernel_depth&&!TASK(candidate).termination_point&&!TASK(candidate).parked))){next=candidate;break;}
    }
#ifdef SDOS_CPUS
    if(next<0)next=IDLE(cpu-cpus);
#endif
    switch_to(next);
    irq_restore(flags);
    supervise_media();
}
/* Interrupts are off. Returns when this task runs again, perhaps on another processor. */
static void switch_to(int next) {
    int previous=current;
    run_since=millis;if(TASK(next).busy)busy_since=millis;
    if(next==previous)return;
    kernel_run_checkpoint(task_at(previous));
#ifndef SDOS_ARM32
    __asm__ volatile("fxsave %0":"=m"(TASK(previous).fx));
#endif
    TASK(previous).cpu=0;
    current=next;
    TASK(next).cpu=(int)(cpu-cpus)+1;
    task_select(next);
    if(next>=0&&TASK(next).tls!=cpu->tls){cpu->tls=TASK(next).tls;load_tls(cpu->tls);}
#ifdef SDOS_CPUS
    /* Its timer: only while it has work. */
    if(cpu!=&cpus[0]&&(next<0||previous<0))cpus_timer(next>=0);
#endif
#ifndef SDOS_ARM32
    __asm__ volatile("fxrstor %0"::"m"(TASK(next).fx));
#endif
    switch_stack(&TASK(previous).sp,TASK(next).sp);
    if(current>=0&&reap_wanted&&!missing_media()&&!media_supervising&&!storage_owner){reap_wanted=0;task_reap_resources();}
}
void task_finish(void) {
    (void)irq_save();
    TASK(current).live=0;reap_wanted=1;
    for(;;)task_yield();
}

void task_fs_internal(int change) {
    init();
    struct Task* task=task_at(current);
    if(change>0) {
        u32 amount=(u32)change;
        task->fs_internal_depth=amount>0xffffffffU-task->fs_internal_depth?
            0xffffffffU:task->fs_internal_depth+amount;
    } else if(change<0) {
        u32 amount=0U-(u32)change;
        task->fs_internal_depth=amount>task->fs_internal_depth?0:task->fs_internal_depth-amount;
    }
}
int task_fs_is_internal(void){init();return TASK(current).fs_internal_depth!=0;}
void task_kernel_enter(void) {TASK(current).kernel_depth++;__asm__ volatile("":::"memory");}
void task_kernel_enter_named(const char* name) {
    /* Establish protection before bookkeeping, just like the unnamed guard. */
    task_kernel_enter();
    struct Task* task=task_at(current);
    if(task->kernel_depth==1) {
        task->call_begun=millis;
        storage_gate(name);
        task->call_admitted=millis;
        task->kernel_call_name=name;
        task->kernel_call_started=ticks;
        task->kernel_call_cpu=task->kernel_run_cpu=task->cpu_ticks;
        task->kernel_max_run=0;
    }
}
/* Whether the current task has used up its turn, rather than being interrupted for
   one that woke up. */
static int slice_over(void) {
    if(TASK(current).busy)return 1;
    return (u32)(millis-run_since)>=QUICK_MS;
}
void task_kernel_leave(void) {
    if(TASK(current).kernel_depth==1)kernel_call_complete(task_at(current));
    __asm__ volatile("":::"memory");if(TASK(current).kernel_depth)TASK(current).kernel_depth--;
    while(!TASK(current).kernel_depth&&missing_media())task_yield();
    /* Do not lose ticks in a burst of short APIs (notably allocator calls).
       The outer call has unwound; shared kernel/driver state is no longer live. */
    if(!TASK(current).kernel_depth&&TASK(current).preempt_pending) {
        TASK(current).preempt_pending=0;preemptions++;reschedule(slice_over());
    }
    while(!TASK(current).kernel_depth&&task_termination_requested(current))task_yield();
}
int task_kernel_call_info(struct KernelCallInfo* out,usize size) {
    if(!out||size<sizeof(*out))return -1;
    usize flags=irq_save();*out=kernel_calls;irq_restore(flags);return 0;
}
int task_in_user_api(void) {return TASK(current).kernel_depth==1;}
void task_app_enter(void) {TASK(current).user=0;TASK(current).kernel_depth=0;__asm__ volatile("":::"memory");while(missing_media())task_yield();}
void task_app_leave(void) {TASK(current).kernel_depth=1;__asm__ volatile("":::"memory");task_storage_enter();}
u32 task_ticks(void) {return ticks;}
u32 task_millis(void) {return millis;}
u32 task_preemptions(void) {return preemptions;}
int task_usage(int id,u32* cpu_ticks,u32* total_ticks,u32* generation) {
    usize flags=irq_save();
    if(id<0 || id>=task_capacity() || !TASK(id).live || !cpu_ticks || !total_ticks || !generation) {
        irq_restore(flags);return -1;
    }
    *cpu_ticks=TASK(id).cpu_ticks;*total_ticks=ticks;*generation=TASK(id).generation;
    irq_restore(flags);return 0;
}
/* The time: always the first processor. */
static void advance_time(u32 ms) {millis+=ms;tick_part+=ms;if(tick_part>=10){tick_part-=10;ticks++;}}
/* ms more for the task that runs. */
static void advance_task(u32 ms) {
    struct Task* task=task_at(current);
    if(idling)return;
    task->interrupt_depth++;
    cpu->part+=ms;
    while(cpu->part>=10){cpu->part-=10;task->cpu_ticks++;}
    if(task->busy)slice-=(int)ms;
#ifdef SDOS_CPUS
    /* Somebody woke up: rather a processor without work than this one. */
    if(cpu_count>1) {
        if(due_set&&(int)(millis-next_due)>=0&&kick())due_set=0;
        if(cpu==&cpus[0]&&first_wanted)wake_wanted=1;
        if(parking)wake_wanted=1;
    }
#endif
    int wanted=ms>=10||wake_wanted||(due_set&&(int)(millis-next_due)>=0)||
        (task->busy?slice<=0:(u32)(millis-run_since)>=QUICK_MS);
    if(preemption_enabled&&wanted) {
        if(task->kernel_depth)task->preempt_pending=1;
        else {preemptions++;reschedule(slice_over());}
    } else if(!task->kernel_depth)lock_offer();
    task->interrupt_depth--;
}
static void advance(u32 ms) {advance_time(ms);advance_task(ms);}
#ifdef SDOS_CPUS
/* One millisecond of a processor. Ring 3 code goes on computing while another processor is
   in the kernel, but not for too long. */
static void tick(void) {
    struct Cpu* me=&cpus[cpus_index()];
    if(me->state==CPU_KERNEL){advance_task(1);return;}
    if(me->state!=CPU_USER)return;
    me->missed++;
    if(!lock_try(me)) {
        if(me->missed<10U)return;
        cpus_enter();
    }
    u32 ms=me->missed;me->missed=0;
    advance_task(ms<10U?ms:9U);
    cpus_leave();
}
void cpus_tick(const usize* frame) {(void)frame;cpus_end_of_interrupt();tick();}
#endif
/* 100 Hz: boards without a faster timer, and tests. */
void task_timer_tick(void) {advance(10);}

#if defined(SDOS_ARM32)
extern void arm_timer_start(void);
void task_preemption_start(void) {init();preemption_enabled=1;arm_timer_start();}
#elif !defined(SDOS_TASK_HOST_TEST)
static inline void pic_out(u16 port,u8 value) {__asm__ volatile("outb %0,%1"::"a"(value),"Nd"(port));}
#ifdef SDOS_X86_64
/* What ran at every SAMPLE_MSth millisecond, to find out over the remote debugger (PEEK)
   where the time goes: the instruction, the kernel call the task is in (0: none). */
enum { SAMPLES = 4096, SAMPLE_MS = 8 };
struct Sample { usize ip; const char* call; u32 task, idle; };
struct Sample* task_samples; volatile u32 task_sample_count;
extern void* kernel_api_mem_alloc(usize size) __attribute__((weak));
#endif
/* EOI precedes switching: another task must receive IRQ0 while this task's
   complete interrupt frame remains on its private stack. */
void task_irq_tick(const usize* frame) {
    pic_out(0x20,0x20);
#ifdef SDOS_X86_64
    if(cpu_count==1&&task_samples&&!(millis%SAMPLE_MS))task_samples[task_sample_count++%SAMPLES]=(struct Sample){idling?0:frame[15],
        idling||!TASK(current).kernel_depth?0:TASK(current).kernel_call_name,(u32)current,(u32)idling};
#else
    (void)frame;
#endif
#ifdef SDOS_CPUS
    if(cpu_count>1){advance_time(1);tick();return;}
#endif
    advance(1);
}
__attribute__((naked,used)) static void timer_entry(void) {
#ifdef SDOS_X86_64
    __asm__ volatile("cld; push %rax; push %rbx; push %rcx; push %rdx; push %rsi; push %rdi; push %rbp;"
        "push %r8; push %r9; push %r10; push %r11; push %r12; push %r13; push %r14; push %r15;"
        "mov %rsp,%rbx; mov %rsp,%rdi; and $-16,%rsp; call task_irq_tick; mov %rbx,%rsp;"
        "pop %r15; pop %r14; pop %r13; pop %r12; pop %r11; pop %r10; pop %r9; pop %r8;"
        "pop %rbp; pop %rdi; pop %rsi; pop %rdx; pop %rcx; pop %rbx; pop %rax; iretq");
#else
    __asm__ volatile("cld; pushal; push %ds; push %es; push %fs; push %gs;"
        "mov %ss,%ax; mov %ax,%ds; mov %ax,%es;"
        "mov %esp,%ebx; and $-16,%esp; sub $12,%esp; push %ebx; call task_irq_tick; mov %ebx,%esp;"
        "pop %gs; pop %fs; pop %es; pop %ds; popal; iret");
#endif
}
__attribute__((naked,used)) static void ignore_irq(void) {
#ifdef SDOS_X86_64
    __asm__ volatile("push %rax; mov $0x20,%al; outb %al,$0xa0; outb %al,$0x20; pop %rax; iretq");
#else
    __asm__ volatile("push %eax; mov $0x20,%al; outb %al,$0xa0; outb %al,$0x20; pop %eax; iret");
#endif
}
static u8 runtime_idt[4096] __attribute__((aligned(16)));
void task_preemption_start(void) {
    (void)irq_save();init();
    /* Every task switch saves x87/MMX/SSE state; enable that state on i686
       too, rather than relying on firmware's CR0/CR4 defaults. */
    usize cr0,cr4;
    __asm__ volatile("mov %%cr0,%0; mov %%cr4,%1":"=r"(cr0),"=r"(cr4));
    cr0=(cr0&~(usize)12)|2;cr4|=(1U<<9)|(1U<<10);
    __asm__ volatile("mov %0,%%cr0; mov %1,%%cr4; fninit"::"r"(cr0),"r"(cr4):"memory");
    struct {u16 limit;usize base;} __attribute__((packed)) old,descriptor;
    __asm__ volatile("sidt %0":"=m"(old));
    usize stride=sizeof(usize)==8?16:8;
    for(usize i=0;i<256*stride;i++)runtime_idt[i]=i<=old.limit?((const u8*)old.base)[i]:0;
    u16 cs;__asm__ volatile("mov %%cs,%0":"=r"(cs));
    for(unsigned i=32;i<48;i++) {
        usize target=(usize)(i==32?timer_entry:ignore_irq);
        u8* gate=runtime_idt+i*stride;
        *(u16*)gate=(u16)target;*(u16*)(gate+2)=cs;
        gate[4]=0;gate[5]=0x8e;*(u16*)(gate+6)=(u16)(target>>16);
#ifdef SDOS_X86_64
        *(u32*)(gate+8)=(u32)(target>>32);*(u32*)(gate+12)=0;
#endif
    }
    descriptor.limit=(u16)(256*stride-1);descriptor.base=(usize)runtime_idt;
    __asm__ volatile("lidt %0"::"m"(descriptor));
    /* Legacy PIC, IRQ0 only. Existing storage/input drivers remain polled. */
    pic_out(0x20,0x11);pic_out(0x80,0);pic_out(0xa0,0x11);pic_out(0x80,0);
    pic_out(0x21,0x20);pic_out(0x80,0);pic_out(0xa1,0x28);pic_out(0x80,0);
    pic_out(0x21,4);pic_out(0x80,0);pic_out(0xa1,2);pic_out(0x80,0);
    pic_out(0x21,1);pic_out(0x80,0);pic_out(0xa1,1);pic_out(0x80,0);
    pic_out(0x21,0xfe);pic_out(0xa1,0xff);
    pic_out(0x43,0x36);pic_out(0x40,1193&255);pic_out(0x40,1193>>8);   /* 1 ms */
#ifdef SDOS_X86_64
    if(!task_samples&&kernel_api_mem_alloc)task_samples=kernel_api_mem_alloc(SAMPLES*sizeof(*task_samples));
#endif
    preemption_enabled=1;
#ifdef SDOS_CPUS
    /* Still without interrupts: nobody else may be in the kernel before the lock is held. */
    int found=(int)cpus_start();
    if(found>1) {
        for(int i=0;i<found;i++){cpus[i].tables=0;cpus[i].tls=cpus[i].idle.tls=0;}
        cpu->tls=TASK(current).tls;
        /* The idle task of processor 0 begins in idle_loop(). */
        usize* sp=(usize*)(idle_stack+sizeof(idle_stack));
        *--sp=0;*--sp=(usize)idle_loop;*--sp=2;for(int i=0;i<6;i++)*--sp=0;
        cpus[0].idle.sp=(usize)sp;
        for(int i=0;i<found;i++)__asm__ volatile("fxsave %0":"=m"(cpus[i].idle.fx));
        lock_next=1;__sync_synchronize();
        cpu_count=found;
    }
#endif
    __asm__ volatile("sti":::"memory");
}
#else
void task_preemption_start(void) {init();preemption_enabled=1;}
#endif
