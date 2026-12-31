#ifndef SDOS_RECORD_H
#define SDOS_RECORD_H
#include "user_api.h"
/* Records the screen and what programs play to an MP4 file. record_step() does one small piece of the
   work and is called again and again; nothing else runs beside it. */
struct RecordOptions {
    char path[512];          /* of the first file, ends in .mp4; later ones are called name-2.mp4 and so on */
    u32 fps;                 /* 5..60 */
    u32 quality;             /* 0 small files, 1 normal, 2 best */
    u32 half;                /* half the width and height */
    u32 seconds;             /* 0: until it is stopped */
    int sound,overwrite;
};
struct RecordInfo {
    u32 seconds;             /* recorded so far, all files together */
    unsigned long long bytes;
    u32 files,width,height;
    int sound;               /* 0: without, although it was asked for */
    int full;                /* it ended because no space was left; what is there can be played */
    char path[520];          /* the file written now or last */
};
struct Recorder;
/* 0: does not work, *why says it in words. */
struct Recorder* record_open(const struct KernelApi* api,const struct RecordOptions* options,const char** why);
/* 1: go on; 0: has ended (seconds are over or no space is left), call record_close; -1: failed, too. */
int record_step(struct Recorder* r);
void record_info(const struct Recorder* r,struct RecordInfo* info);
/* Finishes the file and frees everything. 0, or -1 with *why; info (if not 0) says what there is now. */
int record_close(struct Recorder* r,struct RecordInfo* info,const char** why);
#endif
