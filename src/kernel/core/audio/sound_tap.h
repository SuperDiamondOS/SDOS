#ifndef SDOS_SOUND_TAP_H
#define SDOS_SOUND_TAP_H
#include "sound_capture.h"
/* What programs play, put aside for a screen recorder (sound_capture.h). Used by audio.c only. */
struct SoundFormat {u32 rate;u8 channels,bits;};
#define TAP_NEXT (~(usize)0)
int sound_tap_control(struct SoundCapture* request,int task,u32 now_ms);
int sound_tap_on(u32 now_ms);                 /* does somebody record? */
/* frames were handed to the device, which then had queued frames to play; TAP_NEXT: not known. */
void sound_tap_write(const struct SoundFormat* format,const void* pcm,usize frames,usize queued,u32 now_ms);
u32 sound_tap_ahead(u32 now_ms);              /* 48000ths of a second that are not played yet */
void sound_tap_stop(int played,u32 now_ms);   /* not played: what is ahead is never heard */
#endif
