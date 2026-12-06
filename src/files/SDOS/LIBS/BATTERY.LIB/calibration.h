#ifndef SDOS_BATTERY_CALIBRATION_H
#define SDOS_BATTERY_CALIBRATION_H
static int battery_calibrate(const struct KernelApi* api,
    unsigned long long (*cycles)(void),unsigned long long* ticks_per_us,
    unsigned long long* epoch,int invariant_tsc) {
    if(invariant_tsc&&*ticks_per_us&&cycles()>=*epoch)return 1;
    *ticks_per_us=0;
    if(!api->rtc_get_time)return 0;
    struct RtcDateTime t;
    unsigned long long first=0,limit=cycles()+30000000000ULL;
    u32 start=api->uptime_ms?api->uptime_ms():0;
    int previous=-1;
    for(u32 i=0;i<1000000U && cycles()<limit;i++) {
        if(api->uptime_ms&&(u32)(api->uptime_ms()-start)>=3000U)break;
        if(api->rtc_get_time&&api->rtc_get_time(&t)==0) {
            if(previous<0)previous=t.second;
            if(t.second!=previous) {
                unsigned long long edge=cycles();
                /* A scheduler delay may skip RTC seconds. Never infer a TSC
                   frequency from a nonadjacent pair of edges. */
                if(first&&t.second==(previous+1)%60) {
                    *ticks_per_us=(edge-first)/1000000ULL;*epoch=edge;
                    return *ticks_per_us!=0;
                }
                first=edge;previous=t.second;
            }
        }
        /* RTC UIP is a retryable snapshot failure, not a reason to spin in
           the kernel or abort calibration at the first second boundary. */
        if(api->yield)api->yield();
    }
    return 0;
}
#endif
