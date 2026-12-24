#ifndef SDOS_SI_COMPUTE_H
#define SDOS_SI_COMPUTE_H
#include "si_dma.h"
#define RADEON_SHADER_CODE 0x120000U
#define RADEON_SHADER_INPUT 0x124000U
#define RADEON_SHADER_TRIANGLES 192U
struct RadeonTriangle {int xyz[9];unsigned color;};
struct RadeonCompute {
    struct RadeonDmaIo io;
    RadeonAddress base;
    unsigned saved[32],wptr,sequence,fence,rptr,submissions,dispatches;
    int active,failed;
};
int radeon_compute_start(struct RadeonCompute*,const struct RadeonDmaIo*,RadeonAddress,
                         const unsigned char* pfp,const unsigned char* me,const unsigned char* ce);
int radeon_compute_frame(struct RadeonCompute*,unsigned width,unsigned height,
                         const struct RadeonTriangle*,unsigned count,unsigned background);
/* Runs a shader with s[0:3] = size bytes from base, s4 = params, s[5:6] = group. */
int radeon_compute_run(struct RadeonCompute*,unsigned code,unsigned rsrc1,unsigned size,unsigned params,unsigned x,unsigned y);
/* The same without waiting for the end; ticket says which run it is. radeon_compute_done:
   1 the run has ended, 0 not yet, negative: the card does not work any more. */
#define RADEON_COMPUTE_WAITING 8U
int radeon_compute_begin(struct RadeonCompute*,unsigned code,unsigned rsrc1,unsigned size,unsigned params,unsigned x,unsigned y,unsigned* ticket);
int radeon_compute_copy(struct RadeonCompute*,RadeonAddress from,RadeonAddress to,unsigned bytes,unsigned* ticket);
int radeon_compute_done(struct RadeonCompute*,unsigned ticket);
int radeon_compute_test(struct RadeonCompute*);
int radeon_compute_stop(struct RadeonCompute*);
#endif
