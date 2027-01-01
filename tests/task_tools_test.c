#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "task_model.h"
#include "../src/files/SDOS/TERM/TOOLS/TASKCLI.BIN/main.c"

static char output[16384];static const char* command;
static int killed,calls,refuse,count=3;
static u32 sample_ticks,generation=1;
static struct ProcessInfo processes[513]={
    {.pid=1,.ppid=0,.state=PROC_STATE_READY,.path="/SDOS/TERMINAL.BIN"},
    {.pid=2,.ppid=1,.state=PROC_STATE_READY,.path="/SDOS/CLOCK.BIN",.args="test"},
    {.pid=3,.ppid=1,.state=PROC_STATE_RUNNING,.path="/SDOS/TASKCLI.BIN"}
};
static void print(const char* s){assert(strlen(output)+strlen(s)<sizeof(output));strcat(output,s);}
static const char* args(void){return command;}
static int pid(void){return 3;}
static int list(usize i,struct ProcessInfo* p){if(i>=(usize)count)return 0;*p=processes[i];return 1;}
static int kill(int p){calls++;if(refuse)return -1;killed=p;return 0;}
static int usage(struct SystemUsage* u,usize size){
    assert(size==sizeof(*u));*u=(struct SystemUsage){.heap_total=10240,.heap_used=4096,.heap_free=6080,
        .heap_metadata=64,.heap_largest_free=5000,.allocations=2,.process_count=3,.process_capacity=32,.uptime_ms=4500};return 0;
}
static u32 uptime(void){return sample_ticks*10;}
static void yield(void){sample_ticks++;}
static int proc_usage(int p,struct ProcessUsage* u,usize size) {
    assert(size==sizeof(*u));
    *u=(struct ProcessUsage){.pid=p,.generation=generation,.cpu_ticks=sample_ticks/(p==2?2:4),
        .scheduler_ticks=sample_ticks,.ticks_per_second=100,.heap_owned_bytes=4096,
        .stack_reserved_bytes=131072,.image_reserved_bytes=262144,.heap_allocations=2};return 0;
}
static const struct KernelApi api={.print=print,.get_command_line=args,.proc_list=list,.proc_getpid=pid,
    .proc_kill=kill,.system_usage=usage,.proc_usage=proc_usage,.uptime_ms=uptime,.yield=yield,.mem_alloc=malloc,.mem_free=free};
static void run(const char* s){output[0]=0;command=s;app_main(&api);}
int main(void){
    int p;assert(task_parse_pid(" 2147483647 ",&p)&&p==2147483647);
    const char* bad[]={"0","-1","+1","2147483648","999999999999999999999","1x","1 2",""};
    for(unsigned i=0;i<sizeof(bad)/sizeof(*bad);i++)assert(!task_parse_pid(bad[i],&p));
    run("PS");assert(strstr(output,"TERMINAL.BIN")&&strstr(output,"Live processes: 3"));
    assert(strstr(output,"25.0%")&&strstr(output,"50.0%")&&strstr(output,"not RSS"));
    run("usage");assert(strstr(output,"4096 bytes")&&strstr(output,"not all physical RAM"));
    run("info 2");assert(strstr(output,"CLOCK.BIN")&&strstr(output,"Args: test"));
    assert(strstr(output,"Owned API heap: 4096 bytes")&&strstr(output,"Reserved stack: 131072 bytes"));
    run("term 1");assert(calls==1&&killed==1&&strstr(output,"children"));
    run("term 3");assert(calls==2&&killed==3);calls=0;
    run("term 99");assert(!calls&&strstr(output,"not found"));
    run("term -2");assert(!calls&&strstr(output,"Usage:"));
    run("ps term 2");assert(!calls&&strstr(output,"extra arguments"));
    run("help term 2");assert(!calls&&strstr(output,"extra arguments"));
    run("term 2");assert(killed==2&&calls==1&&strstr(output,"Termination requested"));
    refuse=1;run("term 2");assert(calls==2&&strstr(output,"protected"));
    struct TaskModel model={0};task_refresh(&model,&api);assert(model.count==3&&model.selected==1&&model.usage_valid);
    assert(model.rows[0].usage_valid&&!model.rows[0].cpu_valid);
    sample_ticks+=100;task_refresh(&model,&api);
    assert(model.rows[0].cpu_valid&&model.rows[0].cpu_permille==250);
    /* Reordering preserves PID histories rather than mixing row counters. */
    struct ProcessInfo temp=processes[0];processes[0]=processes[1];processes[1]=temp;
    sample_ticks+=100;task_refresh(&model,&api);
    assert(model.rows[0].pid==2&&model.rows[0].cpu_permille==500);
    temp=processes[0];processes[0]=processes[1];processes[1]=temp;
    generation++;sample_ticks+=100;task_refresh(&model,&api);assert(!model.rows[0].cpu_valid);
    model.selected=model.confirm_pid=2;task_refresh(&model,&api);assert(model.confirm_pid==2);
    processes[1]=processes[2];count=2;task_refresh(&model,&api);
    assert(model.confirm_pid==0&&model.selected==1); // Never confirm a reused row index.
    model.selected=3;task_scroll(&model,1);assert(model.top==1);
    model.selected=1;task_scroll(&model,1);assert(!model.top);
    struct ProcessUsage a={.pid=10,.generation=1,.ticks_per_second=100,.scheduler_ticks=0xfffffff0U,.cpu_ticks=0xfffffff8U};
    struct ProcessUsage b=a;u32 cpu=123;
    assert(!task_cpu_sample(&a,&b,&cpu));
    b.scheduler_ticks+=100;b.cpu_ticks+=25;
    assert(task_cpu_sample(&a,&b,&cpu)&&cpu==250);
    b.generation++;assert(!task_cpu_sample(&a,&b,&cpu));b.generation--;
    b.pid++;assert(!task_cpu_sample(&a,&b,&cpu));b.pid--;
    b.ticks_per_second=0;assert(!task_cpu_sample(&a,&b,&cpu));b.ticks_per_second=100;
    b.cpu_ticks=a.cpu_ticks+350;assert(task_cpu_sample(&a,&b,&cpu)&&cpu==3500); /* threads on several processors */
    b.cpu_ticks=a.cpu_ticks+1700;assert(!task_cpu_sample(&a,&b,&cpu));
    a.scheduler_ticks=a.cpu_ticks=0;b.scheduler_ticks=2000000000U;b.cpu_ticks=1000000000U;
    assert(task_cpu_sample(&a,&b,&cpu)&&cpu==500);
    b.cpu_ticks=0;assert(task_cpu_sample(&a,&b,&cpu)&&cpu==0);
    b.cpu_ticks=b.scheduler_ticks;assert(task_cpu_sample(&a,&b,&cpu)&&cpu==1000);
    char percent[16];task_cpu_text(percent,cpu);assert(!strcmp(percent,"100.0%"));
    task_cpu_text(percent,16000);assert(!strcmp(percent,"1600.0%"));
    b.scheduler_ticks=3;b.cpu_ticks=1;assert(task_cpu_sample(&a,&b,&cpu)&&cpu==333);
    b.scheduler_ticks=0x80000000U;assert(!task_cpu_sample(&a,&b,&cpu));
    struct KernelApi missing=api;missing.proc_usage=0;
    task_refresh(&model,&missing);assert(!model.rows[0].usage_valid&&!model.rows[0].cpu_valid);
    count=513;for(int i=0;i<count;i++)processes[i]=(struct ProcessInfo){.pid=i+1};
    task_refresh(&model,&api);assert(model.count==513&&!model.truncated);
    model.selected=513;task_scroll(&model,12);assert(model.top==501);
    task_model_release(&model,&api);assert(!model.rows&&!model.spare);
    puts("PASS: TASKCLI commands, PID validation/protection, usage, stale GUI selection, scrolling");
}
