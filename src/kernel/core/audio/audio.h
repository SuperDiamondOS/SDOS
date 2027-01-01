#ifndef SDOS_AUDIO_H
#define SDOS_AUDIO_H

#include "user_api.h"

void kernel_api_audio_refresh(void);
#define AUDIO_ISA_WINDOW 0x00900000U        /* 64 KiB for each of 4 drivers */
#define AUDIO_ISA_WINDOW_END 0x00940000U
int audio_isa_window_free(void);            /* i686: RAM that nothing else uses? (kernel_api.c) */
usize kernel_api_audio_get_count(void);
int kernel_api_audio_get_info(usize index, struct AudioInfo* out_info);
int kernel_api_audio_set_active(const char* name);
int kernel_api_audio_open(u32 sample_rate, u8 channels, u8 bits_per_sample);
int kernel_api_audio_write(const void* pcm, usize frame_count);
usize kernel_api_audio_frame_bytes(void);      /* of what is open now */
void kernel_api_audio_stop(void);
/* DRIVER RESET (driver_api.h). A program that is playing goes on. */
int audio_has_driver(const char* path);
int audio_reset_driver(const char* path,int (*shutdown)(void));
/* DRIVER DISABLE and ENABLE. A program that is playing goes on without sound and
   is heard again after ENABLE. */
int audio_switch_driver(const char* path,int (*shutdown)(void),int disable);
void kernel_api_audio_poll(void);
usize kernel_api_audio_buffered_frames(void);
int kernel_api_audio_drain(void);
usize kernel_api_audio_writable_frames(void);
int kernel_api_audio_volume(int percent);
int kernel_api_audio_capture(void* request, usize size);    /* sound_capture.h */

#endif
