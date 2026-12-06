#ifndef SDOS_SCREENREC_GIF_H
#define SDOS_SCREENREC_GIF_H
#define REC_WRITE_BUFFER 16384U
typedef int (*GifWrite)(void*,const unsigned char*,unsigned);
struct GifWriter {
    GifWrite write;void* context;
    unsigned used, bytes, width, height;
    int error;
    unsigned char buffer[REC_WRITE_BUFFER];
};
int gif_begin(struct GifWriter*,GifWrite,void*,unsigned,unsigned);
int gif_frame(struct GifWriter*,const unsigned char*,const unsigned char*,unsigned);
int gif_end(struct GifWriter*);
unsigned gif_frame_bytes(unsigned pixels);
#endif
