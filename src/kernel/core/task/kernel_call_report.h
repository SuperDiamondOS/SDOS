#ifndef SDOS_KERNEL_CALL_REPORT_H
#define SDOS_KERNEL_CALL_REPORT_H
#include "user_api.h"
#include "kernel_call_info.h"
static void kernel_call_number(const struct KernelApi* api,u32 value) {
    char digits[12];unsigned n=0;
    do{digits[n++]=(char)('0'+value%10);value/=10;}while(value);
    while(n)api->put_char(digits[--n]);
}
static void kernel_call_sample_report(const struct KernelApi* api,const struct KernelCallSample* sample) {
    api->print(sample->name);api->print(" task/gen ");kernel_call_number(api,sample->task);
    api->put_char('/');kernel_call_number(api,sample->generation);
    api->print(" elapsed/cpu/max-run ms ");kernel_call_number(api,sample->elapsed_ms);
    api->put_char('/');kernel_call_number(api,sample->cpu_ms);
    api->put_char('/');kernel_call_number(api,sample->max_run_ms);
    api->print(" at ");kernel_call_number(api,sample->completed_ms);api->put_char('\n');
}
/* Parent UI can call this from GUIEDIT DEBUG; old kernels simply omit it. */
static void kernel_call_report(const struct KernelApi* api) {
    struct KernelCallInfo info;
    if(!api->monitor_control||api->monitor_control(MONITOR_KERNEL_CALL_INFO,&info,sizeof(info)))return;
    api->print("Kernel calls: ");kernel_call_number(api,info.samples);
    api->print(" slow (>=50 ms without task switch): ");kernel_call_number(api,info.slow_samples);
    api->print(" resolution ms: ");kernel_call_number(api,info.resolution_ms);api->put_char('\n');
    if(info.slow_samples) {
        api->print("Last slow: ");kernel_call_sample_report(api,&info.last);
        api->print("Worst: ");kernel_call_sample_report(api,&info.worst);
    }
    api->print("CPU excludes yielded time; timer-disabled/firmware stalls may be undercounted.\n");
}
#endif
