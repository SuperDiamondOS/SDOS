#ifndef SDOS_GL_DEVICE_H
#define SDOS_GL_DEVICE_H
/* Version 2 device ABI. GPU_TRIANGLES receives Q16 NDC vertices directly;
   that path performs no CPU coverage/depth tests or framebuffer painting. */
#define SDGL_DEVICE_GPU_PIXELS 1U
#define SDGL_DEVICE_GPU_TRIANGLES 2U
struct SdGlDevice {
    unsigned version,capabilities;
    const char* name;
    void* state;
    int (*clear)(void*,unsigned color);
    int (*span)(void*,unsigned x,unsigned y,unsigned count,unsigned color);
    int (*readback)(void*,unsigned char* pixels,unsigned pitch);
    int (*close)(void*);
    int (*triangle)(void*,const int* xyz,unsigned color);
};
#endif
