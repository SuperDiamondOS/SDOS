/* task_storage_pause: while a storage call waits for its drive, computing tasks and calls
   without storage go on; storage calls of others and the end of programs wait. Long writes rest for the others. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "task.h"
void* task_alloc(usize size){return malloc(size);}
void task_free(void* p){free(p);}
void task_select(int id){(void)id;}
static int inside,overlap,paused,cleaned_inside,cleaned,stop;
static int stores[8],frees[8],work;
void task_terminate_cleanup(int id){(void)id;cleaned++;if(inside)cleaned_inside++;}
static void* stacks[8];
static void start(int id,void (*entry)(void)){stacks[id]=malloc(65536);assert(!task_create(id,stacks[id],65536,entry));}
static void storage(void) {
    task_kernel_enter_named("fs_write_file");
    task_storage_enter();
    if(inside++)overlap++;
    for(int i=0;i<20;i++){u32 ms=task_storage_pause();assert(ms>=1);paused++;}
    task_kernel_enter();assert(!task_storage_pause());task_kernel_leave();     /* shutting down: nobody else */
    inside--;
    task_kernel_leave();
}
static void saver(void){int id=task_current();task_app_enter();while(!stop){storage();stores[id]++;task_timer_tick();}task_app_leave();}
static void drawer(void) {
    int id=task_current();task_app_enter();
    while(!stop){
        static const char* const free_calls[]={"print","thread_wake","rtc_get_time","cwd_get","net_transport","net_poll"};
        const char* name=free_calls[work%6];u32 begin=task_millis();
        /* These never stand in line: no time passes at the gate. */
        task_kernel_enter_named(name);assert(task_millis()==begin);if(inside)frees[id]++;task_kernel_leave();
        if(inside)work++;
        task_timer_tick();
    }
    task_app_leave();
}
/* A download on a slow drive and a program that only looks at files now and then. */
static u32 slow_calls,looks,least_rest=0xffffffffU;
static void download(void) {
    u32 last=0;task_app_enter();
    while(slow_calls<6) {
        task_kernel_enter_named("fs_write_area");
        u32 now=task_millis();if(last&&now-last<least_rest)least_rest=now-last;
        for(u32 begin=now;task_millis()-begin<300;)(void)task_storage_pause();
        last=task_millis();slow_calls++;
        task_kernel_leave();task_timer_tick();
    }
    task_app_leave();
}
static void looker(void){task_app_enter();while(slow_calls<6){task_kernel_enter_named("fs_is_file");looks++;task_kernel_leave();task_timer_tick();}task_app_leave();}
static void doomed(void){task_app_enter();for(;;)task_timer_tick();}
int main(void) {
    assert(!task_storage_pause());                      /* before the scheduler, and in task 0 */
    task_preemption_start();assert(!task_storage_pause());task_storage_enter();
    start(1,saver);start(2,saver);start(3,drawer);start(4,doomed);
    for(int i=0;i<200;i++)task_yield();
    while(!inside)task_yield();
    assert(!task_request_terminate(4));task_yield();
    task_storage_enter();                               /* task 0 waits for the drive too */
    assert(task_storage_pause()==0);
    for(int i=0;i<3000;i++)task_yield();
    assert(!task_live(4)&&cleaned==1&&!cleaned_inside);
    assert(!overlap&&stores[1]>2&&stores[2]>2);
    assert(paused>100&&frees[3]>100&&work>100);
    stop=1;for(int i=0;i<3000&&(task_live(1)||task_live(2)||task_live(3));i++)(void)task_wait(0,0,1);
    assert(!task_live(1)&&!task_live(2)&&!task_live(3));
    start(5,download);start(6,looker);
    for(int i=0;i<20000&&(task_live(5)||task_live(6));i++)(void)task_wait(0,0,1);
    assert(!task_live(5)&&!task_live(6)&&slow_calls==6&&looks>30&&least_rest>=500&&least_rest<1000);
    printf("PASS: storage pauses: %d+%d storage calls never overlap, %d free calls and %d turns meanwhile\n",stores[1],stores[2],frees[3],work);
    return 0;
}
