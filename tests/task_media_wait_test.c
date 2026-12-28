#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "task.h"
#include "media_wait_render.h"
static u32 missing,polls,last_poll,detect_mask,clear_after,overlay_mask;
static int storage_busy,app_steps,frozen_steps,idles,quit,api_unwound,app_returned,require_unwind;
static int shown[4],restored,recursive;
static int failed_restores,clear_in_idle;
void task_select(int id){(void)id;}
u32 fat32_required_missing_mask(void){return missing;}
int fat32_required_busy(void){return storage_busy;}
int desktop_media_wait(u32 mask){
    assert(!task_current()&&task_media_quiescent());
    if(mask){assert(mask<=3);shown[mask]++;overlay_mask=mask;}
    else {
        assert(overlay_mask&&media_wait_mask());
        if(failed_restores){failed_restores--;return 0;}
        overlay_mask=0;restored++;
    }
    return 1;
}
u32 fat32_required_poll(void){
    assert(!task_current()&&task_media_quiescent()&&!storage_busy);
    if(polls)assert((u32)(task_ticks()-last_poll)>=MEDIA_WAIT_POLL_TICKS);
    last_poll=task_ticks();polls++;
    if(require_unwind)assert(api_unwound&&!app_returned);
    if(detect_mask){missing=detect_mask;detect_mask=0;frozen_steps=app_steps;}
    if(missing){assert(app_steps==frozen_steps);if(clear_after&&!--clear_after)missing=0;}
    recursive++;task_yield();media_wait_step(task_ticks());assert(recursive==1);recursive--;
    return 0; /* A successful probe is NOT an identity-verified resume. */
}
void media_wait_idle(void){
    assert(!task_current()&&media_wait_mask()&&!storage_busy&&app_steps==frozen_steps);
    if(clear_in_idle){missing=0;clear_in_idle=0;assert(media_wait_mask());}
    idles++;task_timer_tick();
}
static void app(void){task_app_enter();while(!quit){app_steps++;task_yield();}task_app_leave();}
static void in_api(void){
    task_app_enter();task_kernel_enter();task_yield();
    api_unwound=1;task_kernel_leave();assert(!missing);app_returned=1;task_app_leave();
}
/* Like the terminal while the program it started runs. */
static int parked_quit,parked_rounds;
static void parked(void){
    task_app_enter();task_kernel_enter();
    while(!parked_quit){parked_rounds++;task_park(2);}
    task_kernel_leave();task_app_leave();
}
int main(void){
    void* stack=malloc(131072);assert(stack);task_preemption_start();task_yield();
    assert(!task_create(1,stack,131072,app));
    for(int i=0;i<1000;i++)task_yield();
    assert(app_steps==1000&&!polls&&!idles);
    for(int i=0;i<49;i++)task_timer_tick();
    assert(!polls);task_yield();assert(!polls);
    task_timer_tick();assert(!polls);task_yield();assert(polls==1); /* Never poll in IRQ0. */
    for(u32 mask=1;mask<=3;mask++){
        missing=mask;frozen_steps=app_steps;clear_after=3;u32 before=polls;int slept=idles;
        task_yield();assert(!missing&&polls==before+3&&shown[mask]==1&&!overlay_mask);
        assert(app_steps==frozen_steps+1&&idles>slept);
    }
    storage_busy=1;missing=2;frozen_steps=app_steps;clear_after=1;u32 before=polls;
    task_yield();assert(missing==2&&polls==before&&app_steps==frozen_steps);
    storage_busy=0;task_yield();assert(!missing&&polls==before+1);
    detect_mask=3;clear_after=2;
    for(int i=0;i<50;i++)task_timer_tick();
    before=polls;task_yield();
    assert(!missing&&!detect_mask&&polls==before+2&&shown[3]==2);
    missing=3;frozen_steps=app_steps;clear_after=0;clear_in_idle=1;failed_restores=2;
    task_yield();
    assert(!missing&&!clear_in_idle&&!failed_restores&&!overlay_mask);
    assert(app_steps==frozen_steps+1); /* Restoring scanout is part of the pause. */
    quit=1;task_yield();assert(!task_live(1));
    assert(!task_create(1,stack,131072,in_api));task_yield();assert(!api_unwound);
    missing=1;frozen_steps=app_steps;clear_after=2;require_unwind=1;
    task_yield();assert(api_unwound&&!app_returned&&!missing&&task_live(1));
    task_yield();assert(app_returned&&!task_live(1));
    assert(restored==7&&!overlay_mask);
    assert(!task_create(1,stack,131072,parked));require_unwind=0;task_yield();assert(parked_rounds==1);
    missing=2;frozen_steps=app_steps;clear_after=2;
    for(int i=0;i<5&&missing;i++)task_yield();
    assert(!missing&&!overlay_mask&&restored==8&&task_live(1)); /* A waiting API does not stop the recovery. */
    int rounds=parked_rounds;for(int i=0;i<20;i++){task_timer_tick();task_yield();}assert(parked_rounds>rounds);
    parked_quit=1;for(int i=0;i<20;i++){task_timer_tick();task_yield();}assert(!task_live(1));free(stack);
    puts("PASS task media pause: healthy cheap path, 1/2/3 masks, app freeze, API unwind, task-0-only polling, IRQ exclusion, recursive-yield guard and verified resume");
}
