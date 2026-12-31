#ifndef SDOS_MP4_WRITER_H
#define SDOS_MP4_WRITER_H
#include "h264enc.h"
/* Writes an MP4 file from its start to its end, never going back: pictures and sound in pieces of
   about a second, and the list of them (moov) last. Without that list no player opens the file. */
struct Mp4;
struct Mp4Options {
    int width,height,fps;
    const u8 *sps,*pps;int sps_size,pps_size;
    int sound;                       /* AAC, 48000 Hz stereo, frames of 1024 */
    int (*append)(void* context,const void* data,usize size);     /* 0 if it was written */
    void* context;
};
/* All that return int: 0, or -1 when memory or the file failed. */
struct Mp4* mp4_open(const struct EncMemory* memory,const struct Mp4Options* options);
int mp4_picture(struct Mp4* m,const u8* data,u32 size,int key);
int mp4_sound(struct Mp4* m,const u8* data,u32 size);
unsigned long long mp4_size(const struct Mp4* m);     /* what the file would have if it ended now */
int mp4_end(struct Mp4* m,u32 sound_samples);         /* writes the rest; how many samples are to be heard */
void mp4_close(struct Mp4* m);
#endif
