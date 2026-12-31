#ifndef SDOS_H264ENC_H
#define SDOS_H264ENC_H
#include "user_api.h"
/* A small H.264 encoder for pictures of a screen (constrained baseline profile): what did not
   change costs nothing, the rest is coded anew, without looking for movement. */
struct H264Enc;
struct EncMemory {void* (*get)(usize);void (*free)(void*);};
#define H264_QP_MIN 16
#define H264_QP_MAX 48
/* width and height: even, 16..1920 and 16..1088. 0: no memory, or another size. */
struct H264Enc* h264enc_open(const struct EncMemory* memory,int width,int height,int fps);
void h264enc_close(struct H264Enc* e);
/* The next picture, 0x00RRGGBB; 0: the same as before. key: one that can be started from (the first
   always is). *out gets NAL units, each behind its length (4 bytes); *was_key what it became.
   Returns the number of bytes, or -1. */
int h264enc_frame(struct H264Enc* e,const u32* pixels,int stride,int key,int qp,const u8** out,int* was_key);
/* One more picture exactly like the last, in no time (h264enc_frame with 0 also improves it). Not the first one. */
int h264enc_same(struct H264Enc* e,const u8** out);
/* The parameter sets for the avcC box, without lengths. */
int h264enc_sps(const struct H264Enc* e,const u8** data);
int h264enc_pps(const struct H264Enc* e,const u8** data);
#endif
