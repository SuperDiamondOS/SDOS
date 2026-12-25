#ifndef SDAL_H
#define SDAL_H
/* Between the OpenAL mixer (al.c) and the platform. */
#define SDAL_RATE 44100
/* How many speakers the sound is made for: 2, 4 (front, back), 6 (5.1) or 8 (7.1), in the order of WAV
   files: front left, front right, [middle, bass,] back left, back right, side left, side right.
   sdal_start says it before it plays; anything else means 2. */
void sdal_speakers(int n);
/* Makes "frames" frames of 16-bit sound for these speakers; returns how many sources played (0 = silence). */
int sdal_mix(short* out, int frames);
/* Given by the platform: start and stop playing what sdal_mix makes. start returns 0 without sound hardware. */
int sdal_start(void);
void sdal_stop(void);
#endif
