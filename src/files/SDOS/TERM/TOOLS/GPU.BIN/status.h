#ifndef SDOS_GPU_STATUS_H
#define SDOS_GPU_STATUS_H
#include "timing.h"
#include "../../../GUI/CORE/GUI.BIN/gui_common.h"
static inline void gpu_status_draw(struct GuiCanvas* canvas,const struct GuiWindowFrame* window,
                                   const struct GpuTiming* timing,int hardware) {
    char fps[16];gpu_fps_text(timing,fps);
    int right=window->x+window->w-106;
    if(right<window->x+6)right=window->x+6;
    /* Confine both labels to the footer, including narrow/rescaled windows. */
    gui_clip_rect(canvas,window->x+2,window->y+window->h-16,right-window->x-8,14);
    gui_draw_text(canvas,window->x+6,window->y+window->h-14,231,
                  hardware?"RADEON GCN | Q/Esc":"SOFTWARE | Q/Esc");
    gui_clip_rect(canvas,right,window->y+window->h-16,window->x+window->w-2-right,14);
    gui_draw_text(canvas,right,window->y+window->h-14,231,fps);
    gui_clip_reset(canvas);
}
#endif
