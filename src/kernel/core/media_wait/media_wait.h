#ifndef SDOS_MEDIA_WAIT_H
#define SDOS_MEDIA_WAIT_H
#include "types.h"
#define MEDIA_WAIT_SYS 1U
#define MEDIA_WAIT_DATA 2U
#define MEDIA_WAIT_POLL_TICKS 50U
/* Cached only, including in IRQs. Holds the pause through display restoration;
   only the filesystem's identity-verified missing mask can start a resume. */
u32 media_wait_mask(void);
int media_wait_due(u32 now);
int media_wait_storage_busy(void);
/* Task-0 supervisory context only, with IRQs enabled and APIs quiescent. */
void media_wait_step(u32 now);
void media_wait_idle(void);
struct MediaWaitSurface {volatile u8* pixels;int width,height;};
/* Resident display adapters; no modeset, font load, or filesystem access.
   An accepted surface must stay valid until the wait has restored it. */
int media_wait_primary_surface(struct MediaWaitSurface* out);
void media_wait_primary_present(void);
#endif
