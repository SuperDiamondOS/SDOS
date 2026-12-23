#ifndef SDOS_MONITORS_H
#define SDOS_MONITORS_H
#include "monitor_api.h"
int monitor_control(u32 operation,void* data,usize size);
int monitors_begin(int* width,int* height);
void monitors_end(void);
void monitors_present(const u8* pixels,int stride,int x,int y,int width,int height);
/* deep (or 0): exact colours for pixels with 255 in the top byte. Mirrors and
   displays of other adapters show the palette index in pixels instead. */
void monitors_present32(const u8* pixels,const u32* deep,int stride,int x,int y,int width,int height);
/* Last canvas given to monitors_present while running; -1 if none. */
int monitors_last_frame(const u8** pixels,int* stride,int* width,int* height);
void monitors_palette(u8 index,u8 r,u8 g,u8 b);
/* Copy the current indexed scanout palette as 256 RGB888 triplets. No I/O. */
void monitors_current_palette(u8 rgb[768]);
int monitors_poll(void);
void monitors_extent(int* width,int* height);
void monitors_canvas_ready(int width,int height);
void monitors_pointer_extent(int* width,int* height);
void monitors_recover_window(int* x,int* y,int width);
void monitors_constrain_pointer(int* x,int* y);
int desktop_physical_mode(int width,int height);
/* Physical mode, without per-window dimension virtualization. */
int desktop_physical_info(struct VideoInfo* info);
#endif
