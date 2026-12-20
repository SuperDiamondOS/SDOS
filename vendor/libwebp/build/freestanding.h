#ifndef SDOS_WEBP_FREESTANDING_H
#define SDOS_WEBP_FREESTANDING_H
#define malloc sdos_webp_malloc
#define calloc sdos_webp_calloc
#define free sdos_webp_free
#define memcpy sdos_webp_memcpy
#define memmove sdos_webp_memmove
#define memset sdos_webp_memset
#define memcmp sdos_webp_memcmp
#define abs sdos_webp_abs
/* The decoder's sole call always passes 1.0f; avoid a floating-point ABI. */
#define VP8InitRandom(state, amplitude) sdos_webp_init_random(state)
#endif
