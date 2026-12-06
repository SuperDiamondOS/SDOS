#ifndef SDOS_BOOT_VIDEO_H
#define SDOS_BOOT_VIDEO_H
#include "types.h"
#define BOOT_VIDEO_MAGIC 0x42464453U
#ifndef BOOT_VIDEO_ADDRESS
#define BOOT_VIDEO_ADDRESS 0x0F00U
#endif
struct BootVideo {
    u32 magic, address, width, height, pitch;
    u8 red_shift, green_shift, blue_shift, bpp;
    u32 text_mode, font, version;
};
static inline volatile struct BootVideo* boot_video(void) {
    return (volatile struct BootVideo*)(usize)BOOT_VIDEO_ADDRESS;
}
static inline int boot_video_valid(void) {
#ifdef SDOS_ARM32
    return 0;
#else
    volatile struct BootVideo* v=boot_video();
    return v->magic==BOOT_VIDEO_MAGIC && v->version==1U && v->address>=0x1000000U &&
        v->width>=640U && v->width<=1920U && v->height>=480U && v->height<=1080U &&
        v->pitch>=v->width*4U && v->pitch<=16384U && v->bpp==32U &&
        v->red_shift<=24U && v->green_shift<=24U && v->blue_shift<=24U &&
        !(v->red_shift&7U) && !(v->green_shift&7U) && !(v->blue_shift&7U) &&
        v->red_shift!=v->green_shift && v->red_shift!=v->blue_shift &&
        v->green_shift!=v->blue_shift && v->font==0x5000U &&
        v->pitch*v->height<=0xffffffffU-v->address;
#endif
}
static inline u32 boot_video_rgb(u8 r,u8 g,u8 b) {
    volatile struct BootVideo* v=boot_video();
    return ((u32)r<<v->red_shift)|((u32)g<<v->green_shift)|((u32)b<<v->blue_shift);
}
static inline volatile u16* boot_text_memory(void) {
#ifdef SDOS_ARM32
    extern volatile u16 terminal_arm_cells[2000];
    return terminal_arm_cells;
#else
    return (volatile u16*)(usize)(boot_video_valid()?0x3000U:0xB8000U);
#endif
}
void terminal_framebuffer_refresh(int force);
#endif
