#ifndef SDAL_H
#define SDAL_H
/* Between the OpenAL mixer (al.c) and the platform. */
#define SDAL_RATE 44100
/* Makes "frames" frames of 16-bit stereo; returns how many sources played (0 = silence). */
int sdal_mix(short* out, int frames);
/* Given by the platform: start and stop playing what sdal_mix makes. start returns 0 without sound hardware. */
int sdal_start(void);
void sdal_stop(void);
#endif
