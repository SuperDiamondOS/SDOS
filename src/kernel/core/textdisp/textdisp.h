#ifndef SDOS_TEXTDISP_H
#define SDOS_TEXTDISP_H
#include "types.h"
#define TEXTDISP_ABI 1U
struct TextDisplayFrame {
    const volatile u16* cells;
    u32 columns, rows, cursor, force;
    u8 color;
    volatile u8* framebuffer;
    u32 width, height, pitch;
    const u8* font;
    u8 red_shift, green_shift, blue_shift;
    u32 uart;
};
#ifndef SDOS_TEXTDISP_INFO_DEFINED
#define SDOS_TEXTDISP_INFO_DEFINED
struct TextDisplayInfo {char name[32];int available,active;};
#endif
typedef void (*textdisp_present_fn)(const struct TextDisplayFrame*);
void textdisp_refresh(void);
int textdisp_get_info(usize index,struct TextDisplayInfo* out);
int textdisp_set_active(const char* name);
void terminal_text_frame(struct TextDisplayFrame* frame,int force);
void terminal_set_text_backend(textdisp_present_fn present);
void terminal_set_uart(u32 address);
#endif
