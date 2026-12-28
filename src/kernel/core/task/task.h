#ifndef SDOS_TASK_H
#define SDOS_TASK_H
#include "types.h"
#include "kernel_call_info.h"
#define TASK_BOOT_CAPACITY 32
enum TaskDataKey {
    TASK_DATA_PROCESS, TASK_DATA_PAGING, TASK_DATA_DESKTOP, TASK_DATA_CAPTURE,
    TASK_DATA_RING3,
    TASK_DATA_RING0,     /* struct Ring3Frame* of a guarded ring 0 app run */
    TASK_DATA_PTY,       /* remote console (core/pty) */
    TASK_DATA_COUNT
};
/* Capacity includes task 0. Reserve grows stable slots, never moves contexts.
   Sidecars persist across slot reuse; their subsystem owns reset/free. */
int task_capacity(void);
int task_reserve(int id);
void* task_data(int id, unsigned key);
int task_set_data(int id, unsigned key, void* data);
/* Weak, non-yielding allocation hooks default to the kernel heap. */
void* task_alloc(usize size);
void task_free(void* allocation);
void task_fs_internal(int change);
int task_fs_is_internal(void);
u32 task_uid(int id);
int task_set_uid(int id,u32 uid);
int task_parent(int id);
/* Applications are timer-preemptible; kernel API critical sections defer it. */
int task_create(int id, void* stack, usize size, void (*entry)(void));
void task_yield(void);
/* Cached-media suspension: in-flight APIs may unwind, application code may not.
   Poll admission is task 0 only, outside IRQs and with all APIs quiescent. */
int task_media_quiescent(void);
void task_park(u32 ms);
void task_finish(void);
void task_remove(int id);
int task_current(void);
int task_live(int id);
int task_can_terminate(int id);
int task_request_terminate(int id);
int task_termination_requested(int id);
int task_terminate_ready(int id);
void task_terminate_cleanup(int id);
/* Non-yielding hook; reclaim only dead tasks other than task_current(). */
void task_reap_resources(void);
void task_termination_point(int enabled);
void task_select(int id);
/* x86_64: FS base of the current task's ring 3 code (thread-local storage).
   set returns the previous base. Other targets keep the value only. */
usize task_set_tls(usize base);
void task_kernel_enter(void);
void task_kernel_enter_named(const char* name);
void task_kernel_leave(void);
int task_kernel_call_info(struct KernelCallInfo* out,usize size);
int task_in_user_api(void);
void task_app_enter(void);
void task_app_leave(void);
void task_preemption_start(void);
void task_timer_tick(void);
u32 task_ticks(void);
/* Milliseconds since the scheduler started. Steps of 1 on x86, of 10 elsewhere. */
u32 task_millis(void);
/* The current task sleeps until task_wake() with the same key and space, or until
   ms (0xffffffff: no limit) are over. 0: woken, 1: time over. Key 0: only the time. */
int task_wait(usize key,u32 space,u32 ms);
/* Wakes at most count of them; returns how many. */
int task_wake(usize key,u32 space,int count);
/* A driver waits for a drive inside a storage call of the current task: other tasks
   run for about a millisecond. Returns the time that passed, 0 if that is not
   possible now (the driver then waits by itself). Until the drive is done, API calls
   of other tasks that could use storage wait at their start (task_kernel_enter_named). */
u32 task_storage_pause(void);
/* Such a storage call is halfway through: leave alone what it may use. */
int task_storage_busy(void);
/* At the start of every filesystem and disk operation: waits for such a drive. */
void task_storage_enter(void);
u32 task_preemptions(void);
/* Atomic 100 Hz samples. CPU includes time in kernel APIs on this task. */
int task_usage(int id, u32* cpu_ticks, u32* total_ticks, u32* generation);
#endif
