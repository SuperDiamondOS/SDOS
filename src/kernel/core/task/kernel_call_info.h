#ifndef SDOS_KERNEL_CALL_INFO_H
#define SDOS_KERNEL_CALL_INFO_H
#include "types.h"

/* Read-only monitor_control extension; no existing ABI layouts change. */
#define MONITOR_KERNEL_CALL_INFO 0x4b43414cU
#define KERNEL_CALL_SLOW_TICKS 5U
struct KernelCallSample {
    u32 task, generation, completed_ms;
    u32 elapsed_ms, cpu_ms, max_run_ms;
    char name[48];
};
struct KernelCallInfo {
    u32 samples, slow_samples, resolution_ms;
    struct KernelCallSample last, worst;
};
#endif
