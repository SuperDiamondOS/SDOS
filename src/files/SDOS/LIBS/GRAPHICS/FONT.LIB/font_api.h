#ifndef SDOS_FONT_API_H
#define SDOS_FONT_API_H
#include "user_api.h"
#define SDOS_FONT_ABI 1U
#define SDOS_FONT_LIBRARY_PATH "/SDOS/LIBS/GRAPHICS/FONT.LIB"
struct SdosFontMask { unsigned rows[16]; unsigned size; };
/* Contexts own bounded heap caches. Masks are copied into caller storage;
   no borrowed glyph/cache pointers survive a call or library close. */
struct SdosFontApi {
    unsigned version, size;
    void* (*create)(const struct KernelApi*);
    void (*destroy)(void*);
    int (*contains)(unsigned codepoint);
    int (*mask)(void*, unsigned codepoint, unsigned pixels, struct SdosFontMask*);
};
const struct SdosFontApi* sdos_font_api(void);
#endif
