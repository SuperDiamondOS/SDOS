#ifndef SDOS_BROWSER_RETRY_H
#define SDOS_BROWSER_RETRY_H
#include "http_client.h"

#define BROWSER_DOWNLOAD_RETRIES 2U
static int browser_retryable(int method,int error,unsigned retries) {
    /* Only replay reads. Never hide certificate, permission or allocation
       failures, and never duplicate a possibly committed form/cloud save. */
    return !method&&retries<BROWSER_DOWNLOAD_RETRIES&&
        (error==-3||error==-4||error==HTTP_ASYNC_TIMEOUT||error==-1031);
}
static u32 browser_retry_delay(unsigned retries) {return retries?1000U:250U;}
static int browser_retry_due(u32 now,u32 due) {return (int)(now-due)>=0;}
#endif
