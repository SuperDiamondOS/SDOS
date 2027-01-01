#include "task_tools.h"

static void number(const struct KernelApi* api,usize n) {char b[24];task_number(b,n);api->print(b);}
static void field(const struct KernelApi* api,const char* label,usize n) {
    api->print(label);number(api,n);api->print("\n");
}
static void bytes(const struct KernelApi* api,const char* label,usize n) {
    api->print(label);number(api,n);api->print(" bytes (");number(api,n/1024);api->print(" KiB)\n");
}
static void column(const struct KernelApi* api,const char* s,usize width) {
    api->print(s);usize n=0;while(s[n])n++;for(;n<width;n++)api->print(" ");
}
static void numeric_column(const struct KernelApi* api,usize n,usize width) {
    char b[24];task_number(b,n);column(api,b,width);
}
static void process_table(const struct KernelApi* api) {
    struct ProcessInfo p;struct ProcessUsage* before=0;usize sampled=0,capacity=0;
    if(!api->proc_list){api->print("Process API unavailable.\n");return;}
    if(api->proc_usage&&api->uptime_ms&&api->yield) {
        while(api->proc_list(capacity,&p)>0)capacity++;
        if(capacity<=(usize)-1/sizeof(*before)&&api->mem_alloc&&api->mem_free)before=api->mem_alloc(capacity*sizeof(*before));
        if(!before)capacity=0;
        for(usize i=0;i<capacity&&api->proc_list(i,&p)>0;i++)
            if(!api->proc_usage(p.pid,&before[sampled],sizeof(before[0])))sampled++;
        u32 start=api->uptime_ms();
        while((u32)(api->uptime_ms()-start)<1000U)api->yield();
    }
    api->print("PID   PPID  STATE    CPU%   HEAP-KiB STACK-KiB IMAGE-KiB PATH\n");
    usize count=0;
    for(;api->proc_list(count,&p)>0;count++) {
        struct ProcessUsage now={0};u32 cpu=0;int valid=0;
        int usage=api->proc_usage&&api->proc_usage(p.pid,&now,sizeof(now))==0;
        if(usage)for(usize j=0;j<sampled;j++)if(before[j].pid==p.pid) {
            valid=task_cpu_sample(&before[j],&now,&cpu);break;
        }
        numeric_column(api,(usize)p.pid,6);numeric_column(api,(usize)p.ppid,6);
        column(api,task_state(p.state),9);
        char b[16];if(valid)task_cpu_text(b,cpu);column(api,valid?b:"--",7);
        if(usage) {
            numeric_column(api,now.heap_owned_bytes/1024,9);
            numeric_column(api,now.stack_reserved_bytes/1024,10);
            numeric_column(api,now.image_reserved_bytes/1024,10);
        }else api->print("--       --        --        ");
        api->print(p.path);api->print("\n");
    }
    field(api,"Live processes: ",count);
    struct SystemUsage system={0};
    if(api->system_usage&&!api->system_usage(&system,sizeof(system)))field(api,"Processors: ",system.processors?system.processors:1U);
    if(before)api->mem_free(before);
    api->print("CPU: interval tick share (100 Hz, includes kernel calls); -- needs two samples.\n"
               "HEAP: owned API allocations; STACK/IMAGE: reserved backing, not RSS.\n"
               "Excludes library/kernel/shared allocations; task 0 is not listed.\n");
}
static void help(const struct KernelApi* api) {
    api->print("TASKCLI ps          Sample process CPU and memory over one second\n"
               "TASKCLI usage       System heap and sampled process CPU/memory\n"
               "TASKCLI info PID    Show process path and arguments\n"
               "TASKCLI term PID    Terminate a process (unsaved work is lost)\n"
               "TASKCLI help        Show this help\n"
               "Parents, the desktop manager, and unsafe kernel calls are protected.\n"
               "TASKMGR opens the graphical task manager.\n");
}
void app_main(const struct KernelApi* api) {
    const char* args=api->get_command_line?api->get_command_line():"";
    struct ProcessInfo p;int pid;
    if(!args)args="";
    args=task_space(args);
    if(!*args){help(api);return;}
    if(task_word(&args,"help")){if(*args)goto invalid;help(api);return;}
    if(task_word(&args,"ps")) {
        if(*args)goto invalid;
        process_table(api);return;
    }
    if(task_word(&args,"usage")) {
        if(*args)goto invalid;
        struct SystemUsage u={0};
        if(!api->system_usage||api->system_usage(&u,sizeof(u))) {api->print("Usage API unavailable; rebuild the kernel.\n");return;}
        api->print("SYSTEM USAGE\n");
        bytes(api,"Managed heap total: ",u.heap_total);
        bytes(api,"Allocated heap:     ",u.heap_used);
        bytes(api,"Free heap:          ",u.heap_free);
        bytes(api,"Heap metadata:      ",u.heap_metadata);
        bytes(api,"Largest free block: ",u.heap_largest_free);
        field(api,"Active allocations: ",u.allocations);
        field(api,"Live processes:     ",u.process_count);
        field(api,"Allocated slots:    ",u.process_capacity);
        api->print("Process slots grow as needed; available RAM is the limit.\n");
        field(api,"Uptime (seconds):   ",u.uptime_ms/1000U);
        field(api,"Scheduler ticks:    ",u.scheduler_ticks);
        field(api,"Preemptions:        ",u.preemptions);
        api->print("Heap is not all physical RAM: excludes kernel/static/other reservations.\n"
                   "Per-process RSS is not measured.\n");
        process_table(api);return;
    }
    if(task_word(&args,"term")||task_word(&args,"kill")) {
        if(!task_parse_pid(args,&pid)){api->print("Usage: TASKCLI term <positive PID>\n");return;}
        api->print(task_terminate(api,pid));api->print("\n");return;
    }
    if(task_word(&args,"info")) {
        if(!task_parse_pid(args,&pid)){api->print("Usage: TASKCLI info <positive PID>\n");return;}
        if(!task_find(api,pid,&p)){api->print("PID not found.\n");return;}
        field(api,"PID: ",(usize)p.pid);field(api,"Parent PID: ",(usize)p.ppid);
        api->print("State: ");api->print(task_state(p.state));api->print("\nPath: ");api->print(p.path);
        api->print("\nArgs: ");api->print(p.args);api->print("\n");
        struct ProcessUsage u;
        if(api->proc_usage&&!api->proc_usage(pid,&u,sizeof(u))) {
            bytes(api,"Owned API heap: ",u.heap_owned_bytes);
            bytes(api,"Reserved stack: ",u.stack_reserved_bytes);
            bytes(api,"Reserved image: ",u.image_reserved_bytes);
            field(api,"Owned allocations: ",u.heap_allocations);
            field(api,"CPU ticks (lifetime): ",u.cpu_ticks);
            api->print("Reservations are not RSS; use ps for interval CPU%.\n");
        }
        return;
    }
invalid:
    api->print("Unknown command or extra arguments. Use TASKCLI help.\n");
}
