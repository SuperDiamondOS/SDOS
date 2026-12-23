#ifndef SDOS_AUDIO_H
#define SDOS_AUDIO_H

#include "user_api.h"

void kernel_api_audio_refresh(void);
#define AUDIO_ISA_WINDOW 0x00900000U        /* 64 KiB for each of 4 drivers */
#define AUDIO_ISA_WINDOW_END 0x00940000U
void audio_allow_isa_window(int free_ram);  /* i686: from the firmware's memory map */
usize kernel_api_audio_get_count(void);
int kernel_api_audio_get_info(usize index, struct AudioInfo* out_info);
int kernel_api_audio_set_active(const char* name);
int kernel_api_audio_open(u32 sample_rate, u8 channels, u8 bits_per_sample);
int kernel_api_audio_write(const void* pcm, usize frame_count);
void kernel_api_audio_stop(void);
/* DRIVER RESET (driver_api.h). A program that is playing has to open the device again. */
int audio_has_driver(const char* path);
int audio_reset_driver(const char* path,int (*shutdown)(void));
void kernel_api_audio_poll(void);
usize kernel_api_audio_buffered_frames(void);
int kernel_api_audio_drain(void);
usize kernel_api_audio_writable_frames(void);
int kernel_api_audio_volume(int percent);

#endif
