#ifndef SDOS_AACENC_H
#define SDOS_AACENC_H
#include "h264enc.h"
/* AAC-LC, 48000 Hz stereo. Every frame takes 1024 samples of both sides; decoders give them back
   AAC_DELAY samples late, which the MP4 file says. */
#define AAC_FRAME 1024
#define AAC_DELAY 1024
#define AAC_MAX_BYTES 1536
struct AacEnc;
struct AacEnc* aacenc_open(const struct EncMemory* memory);
void aacenc_close(struct AacEnc* e);
int aacenc_frame(struct AacEnc* e,const short* samples,u8 out[AAC_MAX_BYTES]);    /* bytes */
#endif
