#ifndef SDOS_GL_H
#define SDOS_GL_H
#include "sdgl_device.h"
/* Small fixed-point OpenGL-style subset, not a conformant OpenGL
   implementation. Coordinates are Q16 NDC; z runs from -1 (near) to +1. */
#define SDGL_TRIANGLES 4
#define SDGL_COLOR_BUFFER_BIT 0x4000
#define SDGL_DEPTH_BUFFER_BIT 0x100
#define SDGL_NO_ERROR 0
#define SDGL_INVALID_VALUE 0x501
#define SDGL_INVALID_OPERATION 0x502
#define SDGL_DEVICE_LOST 0x507
struct SdGlVertex {int x,y,z;};
struct SdGlContext {
    unsigned char* pixels;
    unsigned short* depth;
    int width,height,color,clear_color,mode,count,error;
    struct SdGlVertex vertices[3];
    struct SdGlDevice device;
    int device_failed;
};
struct SdGlApi {
    unsigned version, hardware_accelerated;
    const char* renderer;
    int (*create)(struct SdGlContext*,unsigned char*,unsigned short*,int,int);
    void (*glClearColor3ub)(struct SdGlContext*,unsigned char,unsigned char,unsigned char);
    void (*glClear)(struct SdGlContext*,unsigned mask);
    void (*glColor3ub)(struct SdGlContext*,unsigned char,unsigned char,unsigned char);
    void (*glBegin)(struct SdGlContext*,int mode);
    void (*glVertex3x)(struct SdGlContext*,int x,int y,int z);
    void (*glEnd)(struct SdGlContext*);
    int (*glGetError)(struct SdGlContext*);
    int (*attachDevice)(struct SdGlContext*,const struct SdGlDevice*);
    int (*glFinish)(struct SdGlContext*);
};
const struct SdGlApi* sdgl_api(void);
#endif
