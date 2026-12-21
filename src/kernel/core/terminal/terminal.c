#include "terminal.h"
#include "boot_video.h"
#include "textdisp.h"
#include "../media_wait/media_wait_render.h"
extern void remote_dbg_tap(char c) __attribute__((weak));

#define VGA_WIDTH 80
#define VGA_HEIGHT 25
#define VGA_MEMORY boot_text_memory()
#define DEFAULT_COLOR 0x07

static usize cursor_row = 0;
static usize cursor_col = 0;
static u8 terminal_color = DEFAULT_COLOR;
static int output_batch;
static textdisp_present_fn text_present;
static u32 uart_address;
static u32 media_overlay_mask;
static u16 media_saved_cells[2000];
#ifdef SDOS_ARM32
volatile u16 terminal_arm_cells[2000];
#endif

void terminal_set_uart(u32 address){uart_address=address;}
void terminal_text_frame(struct TextDisplayFrame* f,int force) {
    *f=(struct TextDisplayFrame){0};
    f->cells=VGA_MEMORY;f->columns=80;f->rows=25;
    f->cursor=media_overlay_mask?~0U:(u32)(cursor_row*80+cursor_col);f->force=force;f->color=terminal_color;f->uart=uart_address;
    if(boot_video_valid()) {
        volatile struct BootVideo* v=boot_video();
        f->framebuffer=(volatile u8*)(usize)v->address;f->width=v->width;f->height=v->height;f->pitch=v->pitch;
        f->font=(const u8*)(usize)v->font;f->red_shift=v->red_shift;f->green_shift=v->green_shift;f->blue_shift=v->blue_shift;
    }
}
void terminal_set_text_backend(textdisp_present_fn present) {
    text_present=present;terminal_framebuffer_refresh(1);
}

void terminal_framebuffer_refresh(int force) {
    if(text_present) {
        if(boot_video_valid()&&!boot_video()->text_mode)return;
        struct TextDisplayFrame f;terminal_text_frame(&f,force);text_present(&f);return;
    }
    static u16 old[2000];
    static int valid,old_cursor=-1;
    static const u8 rgb[16][3]={
        {0,0,0},{0,0,170},{0,170,0},{0,170,170},{170,0,0},{170,0,170},{170,85,0},{170,170,170},
        {85,85,85},{85,85,255},{85,255,85},{85,255,255},{255,85,85},{255,85,255},{255,255,85},{255,255,255}};
    if(!boot_video_valid() || !boot_video()->text_mode) return;
    volatile struct BootVideo* v=boot_video();
    u32 palette[16];
    for(u32 i=0;i<16;i++) palette[i]=boot_video_rgb(rgb[i][0],rgb[i][1],rgb[i][2]);
    int cursor=media_overlay_mask?-1:(int)(cursor_row*80U+cursor_col);
    if(force || !valid) {
        for(u32 y=0;y<v->height;y++) {
            volatile u32* row=(volatile u32*)(usize)(v->address+y*v->pitch);
            for(u32 x=0;x<v->width;x++) row[x]=palette[(terminal_color>>4)&15U];
        }
    }
    for(u32 i=0;i<2000U;i++) {
        u16 cell=VGA_MEMORY[i];
        if(!force && valid && old[i]==cell && (int)i!=cursor && (int)i!=old_cursor) continue;
        old[i]=cell;
        const u8* glyph=(const u8*)(usize)(v->font+(cell&255U)*32U);
        for(u32 y=0;y<16;y++) {
            u8 bits=(int)i==cursor && y>=14U ? 255U : glyph[y];
            volatile u32* row=(volatile u32*)(usize)(v->address+(i/80U*16U+y)*v->pitch+(i%80U)*32U);
            for(u32 x=0;x<8;x++) row[x]=palette[(bits&(128U>>x)) ? (cell>>8)&15U : (cell>>12)&15U];
        }
    }
    valid=1;old_cursor=cursor;
}

static inline void outb(u16 port, u8 value) {
#ifdef SDOS_ARM32
    (void)port;(void)value;
#else
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
#endif
}

static void move_cursor(void) {
    if(text_present){if(!output_batch)terminal_framebuffer_refresh(0);return;}
    if(boot_video_valid()) {
        if(!output_batch) terminal_framebuffer_refresh(0);
        return;
    }
    u16 pos = media_overlay_mask?2000:(u16)(cursor_row * VGA_WIDTH + cursor_col);
    outb(0x3D4, 0x0F);
    outb(0x3D5, (u8)(pos & 0xFF));
    outb(0x3D4, 0x0E);
    outb(0x3D5, (u8)((pos >> 8) & 0xFF));
}

void terminal_media_wait(u32 mask) {
    if(mask==media_overlay_mask)return;
    if(mask) {
        if(!media_overlay_mask)for(usize i=0;i<2000;i++)media_saved_cells[i]=VGA_MEMORY[i];
        media_wait_draw_text(VGA_MEMORY,mask);
    }else for(usize i=0;i<2000;i++)VGA_MEMORY[i]=media_saved_cells[i];
    media_overlay_mask=mask;move_cursor();terminal_framebuffer_refresh(1);
}

static void clear_row(usize row) {
    usize col;
    for (col = 0; col < VGA_WIDTH; col++) {
        VGA_MEMORY[row * VGA_WIDTH + col] = ((u16)terminal_color << 8) | ' ';
    }
}

static void scroll_if_needed(void) {
    usize row;
    usize col;

    if (cursor_row < VGA_HEIGHT) {
        return;
    }

    for (row = 1; row < VGA_HEIGHT; row++) {
        for (col = 0; col < VGA_WIDTH; col++) {
            VGA_MEMORY[(row - 1) * VGA_WIDTH + col] = VGA_MEMORY[row * VGA_WIDTH + col];
        }
    }

    clear_row(VGA_HEIGHT - 1);
    cursor_row = VGA_HEIGHT - 1;
}

void terminal_init(void) {
    terminal_color = DEFAULT_COLOR;
    terminal_clear();
}

void terminal_clear(void) {
    if(media_overlay_mask)return;
    usize row;
    for (row = 0; row < VGA_HEIGHT; row++) {
        clear_row(row);
    }
    cursor_row = 0;
    cursor_col = 0;
    move_cursor();
    terminal_framebuffer_refresh(1);
}

void terminal_set_color(u8 color) {
    if(media_overlay_mask)return;
    terminal_color = color;
}

u8 terminal_get_color(void) {
    return terminal_color;
}

void terminal_put_char(char c) {
    if(remote_dbg_tap)remote_dbg_tap(c);   /* weak: absent in BOOT2 builds */
    if(media_overlay_mask)return;
    if (c == '\r') {
        cursor_col = 0;
        move_cursor();
        return;
    }

    if (c == '\n') {
        cursor_col = 0;
        cursor_row++;
        scroll_if_needed();
        move_cursor();
        return;
    }

    if (c == '\b') {
        if (cursor_col > 0) {
            cursor_col--;
        } else if (cursor_row > 0) {
            cursor_row--;
            cursor_col = VGA_WIDTH - 1;
        } else {
            move_cursor();
            return;
        }

        VGA_MEMORY[cursor_row * VGA_WIDTH + cursor_col] = ((u16)terminal_color << 8) | ' ';
        move_cursor();
        return;
    }

    VGA_MEMORY[cursor_row * VGA_WIDTH + cursor_col] = ((u16)terminal_color << 8) | (u8)c;
    cursor_col++;

    if (cursor_col >= VGA_WIDTH) {
        cursor_col = 0;
        cursor_row++;
        scroll_if_needed();
    }

    move_cursor();
}

void terminal_print(const char* s) {
    output_batch++;
    while (*s) {
        terminal_put_char(*s++);
    }
    output_batch--;
    terminal_framebuffer_refresh(0);
}
