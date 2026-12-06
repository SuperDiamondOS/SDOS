#ifndef SDOS_AUDIO_H
#define SDOS_AUDIO_H

#include "user_api.h"

void kernel_api_audio_refresh(void);
usize kernel_api_audio_get_count(void);
int kernel_api_audio_get_info(usize index, struct AudioInfo* out_info);
int kernel_api_audio_set_active(const char* name);
int kernel_api_audio_open(u32 sample_rate, u8 channels, u8 bits_per_sample);
int kernel_api_audio_write(const void* pcm, usize frame_count);
void kernel_api_audio_stop(void);
void kernel_api_audio_poll(void);
usize kernel_api_audio_buffered_frames(void);
int kernel_api_audio_drain(void);
usize kernel_api_audio_writable_frames(void);
int kernel_api_audio_volume(int percent);

#endif
