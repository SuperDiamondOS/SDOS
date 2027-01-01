#ifndef SDOS_DESKTOP_H
#define SDOS_DESKTOP_H
#include "user_api.h"
int desktop_start(int enabled);
int desktop_control(u32 operation,void* data,usize size);
int desktop_active(void);
int desktop_media_wait(u32 missing_mask);
/* Final scanout only: freezes composition and reuses the desktop framebuffer. */
int desktop_shutdown_ready(const u8* font);
void desktop_raw_mouse_bounds(int max_x,int max_y);
int desktop_can_terminate(int task);
int desktop_dimensions(int* width,int* height);
int desktop_surface(struct GuiSurface* out);
void desktop_region(int x,int y,int width,int height);
void desktop_present(const u8* pixels,int stride);
usize desktop_present_size(int stride);     /* how many bytes of pixels it reads */
void desktop_pump(void);
void desktop_release(int task);
int desktop_inherit(int child,int parent);
int desktop_share_console(int child,int parent);
int desktop_key(void);
int desktop_mouse(struct MouseState* out);
int desktop_write(char c);
int desktop_clear(void);
int desktop_console_attach(int pid);
int desktop_console_read(u16* cells,usize count);
void desktop_input_key(char c);
void desktop_hotkey(void);                  /* Ctrl+Shift+R, also while a game has the keyboard */
int desktop_has_surface(void);
/* Raw display/input, bypassing window virtualization. */
int desktop_raw_mouse(struct MouseState* out);
void desktop_raw_blit(const u8*,int,int,int,int,int);
void desktop_raw_blit32(const u8*,const u32*,int,int,int,int,int);
int desktop_raw_deep(void); /* 1: desktop_raw_blit32 shows exact colours */
#endif
