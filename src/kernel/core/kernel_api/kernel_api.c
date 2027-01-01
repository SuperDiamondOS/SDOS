#include "disk.h"
#include "kernel_api.h"
#include "fs_dispatch.h"
#include "audio.h"
#include "fat32.h"
#include "mouse.h"
#include "keyboard.h"
#include "net.h"
#include "net_dispatch.h"
#include "paging.h"
#include "terminal.h"
#include "boot_video.h"
#include "task.h"
#include "ring3.h"
#include "pty.h"
#include "modules.h"
#include "soft_restart.h"
#include "driver_manager.h"
#include "ipc.h"
#include "sdosappbox_api.h"
#include "users.h"
#include "volume.h"
#include "desktop.h"
#include "../remote_dbg/remote_dbg.h"
#include "monitors.h"
#include "textdisp.h"
#include "rtc_snapshot.h"
#include "cpus.h"
#ifdef SDOS_X86_64
#include "platform64.h"
#endif

/* Apps have no fixed slot: each image is a heap allocation sized to the file
   (x86_64 elf.c, i686/arm32 library.c). Hibernation still snapshots the old
   boot-reserved app region in 256 KiB per-context units. */
#define HIBER_APP_SLOT_SIZE 0x00040000U
#define HIBER_SNAPSHOT_PATH "/SDOS/HIBER.BIN"
#define TERMINAL_APP_PATH "/SDOS/TERM/CORE/TERMINAL.BIN"
#define HIBER_MAGIC 0x52424948U
#define HIBER_VERSION 4U
#define HIBER_APP_MEMORY_ADDRESS 0x01000000U
#define HIBER_APP_CONTEXT_COUNT 33U
#define HIBER_APP_MEMORY_SIZE (HIBER_APP_CONTEXT_COUNT * HIBER_APP_SLOT_SIZE)
#define HIBER_FRAMEBUFFER_ADDRESS 0x00400000U
#define HIBER_FRAMEBUFFER_NEW_ADDRESS 0x00600000U
#define HIBER_FRAMEBUFFER_SIZE 0x00200000U
#define HIBER_TEXT_ADDRESS 0x000B8000U
#define HIBER_TEXT_SIZE 4000U
#define CMDLINE_MAX 1024
#define PROCESS_CAPACITY (task_capacity()-1)
#define LOWMEM_MAPPED_LIMIT 0x00400000U
#define DISPLAY_DRIVERS_DIR "/SDOS/DRIVERS/DISPADAP"
#define MAX_DISPLAY_DRIVERS 8
#define GPU_ACCEL_DRIVERS_DIR "/SDOS/DRIVERS/GPU"
#define MAX_GPU_ACCEL_DRIVERS 4
#define BGA_INDEX_PORT 0x01CEU
#define BGA_DATA_PORT 0x01CFU
#define BGA_DATA_PORT_ALT 0x01D0U
#define BGA_INDEX_ID 0x0U
#define BGA_INDEX_XRES 0x1U
#define BGA_INDEX_YRES 0x2U
#define BGA_INDEX_BPP 0x3U
#define BGA_INDEX_ENABLE 0x4U
#define BGA_INDEX_BANK 0x5U
#define BGA_DISABLED 0x00U
#define BGA_ENABLED 0x01U
#define BGA_ENABLE_LFB 0x40U
#define BGA_ENABLE_NOCLEAR 0x80U
#define VGA_GFX_WIDTH 320
#define VGA_GFX_HEIGHT 200
#define VIDEO_MIN_WIDTH 160
#define VIDEO_MIN_HEIGHT 120
#define VIDEO_MAX_WIDTH 1920
#define VIDEO_MAX_HEIGHT 1080
#define KERNEL_HEAP_BASE 0x02000000U
#define KERNEL_HEAP_SIZE 0x02000000U
#include "heap_region.h"
#define HEAP_BLOCK_MAGIC 0x53444850U
#define HEAP_ALIGNMENT 16U
#define TEXT_FONT_PATH "/SDOS/FONTS/TEXT.FNT"
#define GUI_FONT_PATH "/SDOS/FONTS/GUI.FNT"

static volatile u8* const g_vga_gfx = (volatile u8*)(usize)0x000A0000U;
static int g_video_mode = VIDEO_MODE_TEXT;
static int g_video_backend = VIDEO_BACKEND_VGA;
static int g_video_width = 80;
static int g_video_height = 25;
static u8* g_planar_shadow;
static int g_planar_handle;
static int g_surface_backend=-1;
static usize g_surface_capacity;
static int (*g_planar_mode)(int,int);
static void (*g_planar_present)(const u8*,int,int,int,int,int);
static void (*g_planar_present32)(const u8*,const u32*,int,int,int,int,int);
static void (*g_planar_palette)(u8,u8,u8,u8);
static u8 g_saved_text_font[8192];
static int g_saved_text_font_valid = 0;
static u8 g_gui_font[2048];
static int g_gui_font_valid = 0;

static const u8 g_vga_mode13_regs[] = {
    0x63,
    0x03, 0x01, 0x0F, 0x00, 0x0E,
    0x5F, 0x4F, 0x50, 0x82, 0x54, 0x80, 0xBF, 0x1F,
    0x00, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x9C, 0x8E, 0x8F, 0x28, 0x40, 0x96, 0xB9, 0xA3,
    0xFF,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x05, 0x0F, 0xFF,
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x14, 0x07,
    0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F,
    0x41, 0x00, 0x0F, 0x00, 0x00
};

static const u8 g_vga_mode3_regs[] = {
    0x67,
    0x03, 0x00, 0x03, 0x00, 0x07,
    0x5F, 0x4F, 0x50, 0x82, 0x55, 0x81, 0xBF, 0x1F,
    0x00, 0x4F, 0x0D, 0x0E, 0x00, 0x00, 0x00, 0x00,
    0x9C, 0x8E, 0x8F, 0x28, 0x1F, 0x96, 0xB9, 0xA3,
    0xFF,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x0E, 0x00, 0xFF,
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x14, 0x07,
    0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F,
    0x0C, 0x00, 0x0F, 0x08, 0x00
};

static inline void outb(u16 port, u8 value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline void outw(u16 port, u16 value) {
    __asm__ volatile ("outw %0, %1" : : "a"(value), "Nd"(port));
}

static inline void outl(u16 port, u32 value) {
    __asm__ volatile ("outl %0, %1" : : "a"(value), "Nd"(port));
}

static inline u8 inb(u16 port) {
    u8 value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline u16 inw(u16 port) {
    u16 value;
    __asm__ volatile ("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline u32 inl(u16 port) {
    u32 value;
    __asm__ volatile ("inl %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static u8 cmos_read(u8 reg) {
    outb(0x70, (u8)(reg | 0x80));
    return inb(0x71);
}

static void cmos_write(u8 reg, u8 value) {
    outb(0x70, (u8)(reg | 0x80));
    outb(0x71, value);
}

static void vga_write_regs(const u8* regs) {
    usize i;

    outb(0x3C2, *regs++);

    for (i = 0; i < 5; i++) {
        outb(0x3C4, (u8)i);
        outb(0x3C5, *regs++);
    }

    outb(0x3D4, 0x03);
    outb(0x3D5, (u8)(inb(0x3D5) | 0x80));
    outb(0x3D4, 0x11);
    outb(0x3D5, (u8)(inb(0x3D5) & ~0x80));

    for (i = 0; i < 25; i++) {
        outb(0x3D4, (u8)i);
        outb(0x3D5, *regs++);
    }

    for (i = 0; i < 9; i++) {
        outb(0x3CE, (u8)i);
        outb(0x3CF, *regs++);
    }

    for (i = 0; i < 21; i++) {
        (void)inb(0x3DA);
        outb(0x3C0, (u8)i);
        outb(0x3C0, *regs++);
    }

    (void)inb(0x3DA);
    outb(0x3C0, 0x20);
}

static void vga_set_palette_rgb(u8 index, u8 r, u8 g, u8 b) {
    monitors_palette(index,r,g,b);
    outb(0x3C8, index);
    outb(0x3C9, (u8)(r >> 2));
    outb(0x3C9, (u8)(g >> 2));
    outb(0x3C9, (u8)(b >> 2));
}

static void vga_font_plane_access_begin(void) {
    outw(0x3C4, 0x0100);
    outw(0x3C4, 0x0402);
    outw(0x3C4, 0x0704);
    outw(0x3C4, 0x0300);
    outw(0x3CE, 0x0204);
    outw(0x3CE, 0x0005);
    outw(0x3CE, 0x0006);
}

static void vga_font_plane_access_end(void) {
    outw(0x3C4, 0x0100);
    outw(0x3C4, 0x0302);
    outw(0x3C4, 0x0304);
    outw(0x3C4, 0x0300);
    outw(0x3CE, 0x0004);
    outw(0x3CE, 0x1005);
    outw(0x3CE, 0x0E06);
}

static void vga_save_text_font_once(void) {
    const volatile u8* vram = (const volatile u8*)(usize)0x000A0000U;
    usize i;

    if (g_saved_text_font_valid) {
        return;
    }

    if(boot_video_valid()) {
        const u8* source=(const u8*)(usize)boot_video()->font;
        for(i=0;i<sizeof(g_saved_text_font);i++) g_saved_text_font[i]=source[i];
        g_saved_text_font_valid=1;
        return;
    }
    vga_font_plane_access_begin();
    for (i = 0; i < sizeof(g_saved_text_font); i++) {
        g_saved_text_font[i] = vram[i];
    }
    vga_font_plane_access_end();
    g_saved_text_font_valid = 1;
}

static void vga_restore_text_font(void) {
    volatile u8* vram = (volatile u8*)(usize)0x000A0000U;
    usize i;

    if (!g_saved_text_font_valid) {
        return;
    }

    if(boot_video_valid()) {
        u8* destination=(u8*)(usize)boot_video()->font;
        for(i=0;i<sizeof(g_saved_text_font);i++) destination[i]=g_saved_text_font[i];
        terminal_framebuffer_refresh(1);
        return;
    }
    vga_font_plane_access_begin();
    for (i = 0; i < sizeof(g_saved_text_font); i++) {
        vram[i] = g_saved_text_font[i];
    }
    vga_font_plane_access_end();
}

static void derive_gui_font_from_text(void) {
    usize glyph;
    usize row;

    if (!g_saved_text_font_valid) {
        return;
    }
    for (glyph = 0U; glyph < 256U; glyph++) {
        for (row = 0U; row < 8U; row++) {
            g_gui_font[glyph * 8U + row] =
                (u8)(g_saved_text_font[glyph * 32U + row * 2U] |
                     g_saved_text_font[glyph * 32U + row * 2U + 1U]);
        }
    }
    g_gui_font_valid = 1;
}

void kernel_api_fonts_init(void) {
    usize loaded = 0U;
    usize file_size = 0U;
    int text_font_loaded = 0;

    vga_save_text_font_once();
    if (fat32_get_file_size(TEXT_FONT_PATH, &file_size) == 0 &&
        file_size == sizeof(g_saved_text_font)) {
        loaded = 0U;
        if (fat32_read_file(TEXT_FONT_PATH, g_saved_text_font,
                            sizeof(g_saved_text_font), &loaded) == 0 &&
            loaded == sizeof(g_saved_text_font)) {
            text_font_loaded = 1;
        }
    }
    g_saved_text_font_valid = 1;
    if (text_font_loaded) vga_restore_text_font();
    derive_gui_font_from_text();

    loaded = 0U;
    file_size = 0U;
    if (fat32_get_file_size(GUI_FONT_PATH, &file_size) == 0 &&
        file_size == sizeof(g_gui_font) &&
        fat32_read_file(GUI_FONT_PATH, g_gui_font,
                        sizeof(g_gui_font), &loaded) == 0 &&
        loaded == sizeof(g_gui_font)) {
        g_gui_font_valid = 1;
    }
}

const void* kernel_api_font_get_data(int kind, usize* out_size) {
    if (out_size) {
        *out_size = 0U;
    }
    if (kind == FONT_KIND_TEXT && g_saved_text_font_valid) {
        if (out_size) *out_size = sizeof(g_saved_text_font);
        return g_saved_text_font;
    }
    if (kind == FONT_KIND_GUI && g_gui_font_valid) {
        if (out_size) *out_size = sizeof(g_gui_font);
        return g_gui_font;
    }
    return 0;
}

int kernel_api_font_set_data(int kind, const void* data, usize size) {
    const u8* source = (const u8*)data;
    usize i;

    if (!source) {
        return -1;
    }
    if (kind == FONT_KIND_TEXT && size == sizeof(g_saved_text_font)) {
        for (i = 0U; i < size; i++) g_saved_text_font[i] = source[i];
        g_saved_text_font_valid = 1;
        if (g_video_mode == VIDEO_MODE_TEXT) vga_restore_text_font();
        return 0;
    }
    if (kind == FONT_KIND_GUI && size == sizeof(g_gui_font)) {
        for (i = 0U; i < size; i++) g_gui_font[i] = source[i];
        g_gui_font_valid = 1;
        return 0;
    }
    return -1;
}

static void vga_load_xterm_palette(void) {
    static const u8 basic16[16][3] = {
        {0x00, 0x00, 0x00}, {0x80, 0x00, 0x00}, {0x00, 0x80, 0x00}, {0x80, 0x80, 0x00},
        {0x00, 0x00, 0x80}, {0x80, 0x00, 0x80}, {0x00, 0x80, 0x80}, {0xC0, 0xC0, 0xC0},
        {0x80, 0x80, 0x80}, {0xFF, 0x00, 0x00}, {0x00, 0xFF, 0x00}, {0xFF, 0xFF, 0x00},
        {0x00, 0x00, 0xFF}, {0xFF, 0x00, 0xFF}, {0x00, 0xFF, 0xFF}, {0xFF, 0xFF, 0xFF}
    };
    static const u8 cube_steps[6] = {0, 95, 135, 175, 215, 255};
    int index;
    int r;
    int g;
    int b;

    for (index = 0; index < 16; index++) {
        vga_set_palette_rgb(index, basic16[index][0], basic16[index][1], basic16[index][2]);
    }

    index = 16;
    for (r = 0; r < 6; r++) {
        for (g = 0; g < 6; g++) {
            for (b = 0; b < 6; b++) {
                vga_set_palette_rgb((u8)index++, cube_steps[r], cube_steps[g], cube_steps[b]);
            }
        }
    }

    for (index = 232; index <= 255; index++) {
        u8 v = (u8)(8 + (index - 232) * 10);
        vga_set_palette_rgb((u8)index, v, v, v);
    }
}

static u16 g_bga_data_port = BGA_DATA_PORT;
static u32 g_bga_pci_lfb_addr = 0;
static u32 g_bga_lfb_addr = 0;

static u32 pci_cfg_read_u32(u8 bus, u8 slot, u8 func, u8 offset) {
    u32 address = 0x80000000U |
                  ((u32)bus << 16) |
                  ((u32)slot << 11) |
                  ((u32)func << 8) |
                  ((u32)offset & 0xFCU);
    outl(0xCF8, address);
    return inl(0xCFC);
}

static u32 bga_find_pci_lfb_addr(void) {
    u32 bus;
    u32 slot;
    u32 func;

    for (bus = 0; bus < 256U; bus++) {
        for (slot = 0; slot < 32U; slot++) {
            for (func = 0; func < 8U; func++) {
                u32 id = pci_cfg_read_u32((u8)bus, (u8)slot, (u8)func, 0x00U);
                u16 vendor = (u16)(id & 0xFFFFU);
                u16 device = (u16)((id >> 16) & 0xFFFFU);
                if (vendor == 0xFFFFU) {
                    if (func == 0U) {
                        break;
                    }
                    continue;
                }
                if (vendor == 0x1234U && device == 0x1111U) {
                    u32 bar0 = pci_cfg_read_u32((u8)bus, (u8)slot, (u8)func, 0x10U);
                    if ((bar0 & 0x1U) == 0U) {
                        return bar0 & ~0x0FU;
                    }
                }
            }
        }
    }

    return 0;
}

static void bga_write_reg(u16 index, u16 value) {
    outw(BGA_INDEX_PORT, index);
    outw(g_bga_data_port, value);
}

static u16 bga_read_reg_at_port(u16 index, u16 data_port) {
    outw(BGA_INDEX_PORT, index);
    return inw(data_port);
}

static int bga_probe(void) {
    g_bga_pci_lfb_addr = 0;

    u16 id = bga_read_reg_at_port(BGA_INDEX_ID, BGA_DATA_PORT);
    if (id >= 0xB0C0U && id <= 0xB0CFU) {
        g_bga_data_port = BGA_DATA_PORT;
        g_bga_pci_lfb_addr = bga_find_pci_lfb_addr();
        return 1;
    }

    id = bga_read_reg_at_port(BGA_INDEX_ID, BGA_DATA_PORT_ALT);
    if (id >= 0xB0C0U && id <= 0xB0CFU) {
        g_bga_data_port = BGA_DATA_PORT_ALT;
        g_bga_pci_lfb_addr = bga_find_pci_lfb_addr();
        return 1;
    }

    return 0;
}

static int bga_set_mode_8(int width, int height) {
    u16 enable_bits;
    u16 actual_width;
    u16 actual_height;
    u16 actual_bpp;

    if (width < VIDEO_MIN_WIDTH || height < VIDEO_MIN_HEIGHT ||
        width > VIDEO_MAX_WIDTH || height > VIDEO_MAX_HEIGHT) {
        g_bga_lfb_addr = 0;
        return 0;
    }

    if (!bga_probe()) {
        g_bga_lfb_addr = 0;
        return 0;
    }

    bga_write_reg(BGA_INDEX_ENABLE, BGA_DISABLED);
    bga_write_reg(BGA_INDEX_XRES, (u16)width);
    bga_write_reg(BGA_INDEX_YRES, (u16)height);
    bga_write_reg(BGA_INDEX_BPP, 8U);
    bga_write_reg(BGA_INDEX_BANK, 0U);
    enable_bits = BGA_ENABLED | BGA_ENABLE_NOCLEAR;
    g_bga_lfb_addr = 0;
    if (g_bga_pci_lfb_addr != 0U) {
        enable_bits = (u16)(enable_bits | BGA_ENABLE_LFB);
        g_bga_lfb_addr = g_bga_pci_lfb_addr;
    }
    bga_write_reg(BGA_INDEX_ENABLE, enable_bits);

    actual_width = bga_read_reg_at_port(BGA_INDEX_XRES, g_bga_data_port);
    actual_height = bga_read_reg_at_port(BGA_INDEX_YRES, g_bga_data_port);
    actual_bpp = bga_read_reg_at_port(BGA_INDEX_BPP, g_bga_data_port);
    if (actual_width != (u16)width || actual_height != (u16)height || actual_bpp != 8U) {
        g_bga_lfb_addr = 0;
        bga_write_reg(BGA_INDEX_ENABLE, BGA_DISABLED);
        return 0;
    }

    return 1;
}

static int video_uses_surface(void) {
    return g_video_backend==VIDEO_BACKEND_VGA640 || g_video_backend==VIDEO_BACKEND_FRAMEBUFFER;
}
static volatile u8* video_framebuffer_base(void) {
    if(video_uses_surface() && g_planar_shadow) return g_planar_shadow;
    if (g_video_backend == VIDEO_BACKEND_BGA && g_bga_lfb_addr != 0U) {
        return (volatile u8*)(usize)g_bga_lfb_addr;
    }
    return g_vga_gfx;
}

static void video_flush_planar(int x,int y,int w,int h) {
    if(video_uses_surface() && g_planar_present && g_planar_shadow)
        g_planar_present(g_planar_shadow,g_video_width,x,y,w,h);
}

static u32 video_pixel_count(void) {
    return (u32)g_video_width * (u32)g_video_height;
}

static void video_put_pixel_clipped(int x, int y, u8 color) {
    volatile u8* fb;

    if (x < 0 || y < 0 || x >= g_video_width || y >= g_video_height) {
        return;
    }

    fb = video_framebuffer_base();
    fb[(u32)y * (u32)g_video_width + (u32)x] = color;
}

static void video_draw_char_8x8(int x, int y, u8 color, char c) {
    const u8* glyph;
    int row;
    int col;
    u8 ch = (u8)c;

    if (ch < 32 || ch > 126) {
        ch = (u8)'?';
    }
    if (!g_gui_font_valid) {
        return;
    }
    glyph = g_gui_font + ((u32)ch * 8U);

    for (row = 0; row < 8; row++) {
        u8 bits = glyph[row];
        for (col = 0; col < 8; col++) {
            if ((bits & (u8)(1U << (7 - col))) != 0U) {
                video_put_pixel_clipped(x + col, y + row, color);
            }
        }
    }
}

static char g_current_cmdline[CMDLINE_MAX];
#include "random.h"
void kernel_api_random(void* out, usize size) { random_bytes(out, size); }
#include "pty_api.h"
static int g_current_pid = 0;
static int g_next_pid = 1;
struct Capture {char* data;usize capacity,length;};
static struct Capture* capture_at(int id){return task_data(id,TASK_DATA_CAPTURE);}
static int g_kbd_shift = 0;
static int g_kbd_ctrl = 0;
static int g_kbd_extended = 0;
static char g_pending_key = 0;
static struct KeyboardParser g_keyboard;
static int g_keyboard_owner = -1;
static int g_acpi_scanned = 0;
static int g_acpi_present = 0;
static int g_acpi_s3_supported = 0;
static int g_display_initialized = 0;

struct KernelDisplayDriver {
    char name[GPU_NAME_MAX];
    char driver_path[GPU_DRIVER_PATH_MAX];
    int active;
    int available;
    int is_builtin;
    int backend;
};

static struct KernelDisplayDriver g_display_drivers[MAX_DISPLAY_DRIVERS];
static usize g_display_driver_count = 0;

typedef int (*display_driver_int_fn_t)(void);
typedef int (*gpu_driver_int_fn_t)(void);
typedef void (*gpu_blit_rect_fn_t)(volatile u8*, int, const u8*, int,
                                   int, int, int, int);
typedef void (*gpu_fill_rect_fn_t)(volatile u8*, int, int, int, int, int, u8);

struct KernelGpuDriver {
    char name[GPU_NAME_MAX];
    char driver_path[GPU_DRIVER_PATH_MAX];
    int active;
    int available;
    int is_builtin;
    int handle;
    gpu_blit_rect_fn_t blit_rect;
    gpu_fill_rect_fn_t fill_rect;
};

static struct KernelGpuDriver g_gpu_drivers[MAX_GPU_ACCEL_DRIVERS];
static usize g_gpu_driver_count;
static int g_gpu_initialized;

struct EnvBlock;
struct KernelProcess {
    int used;
    int pid;
    int parent_pid;
    int mem_group;    /* programs that share memory given with mem_give: the pid of the first; children too */
    int page_context;
    int state;
    int exit_code;
    int is_background;
    char path[PROC_PATH_MAX];
    char args[PROC_ARGS_MAX];
    void* stack;
    void* image;
    void* user_stack; /* ring 3 app stack while it runs */
    /* Threads (kernel_api_thread_create): owner task, its pid and context. */
    int thread_owner, owner_pid, thread_ring3;
    void (*thread_entry)(void*);
    void* thread_arg;
    usize thread_stack;
    /* Loaded app image, for crash reports (the owner's, for threads). */
    usize image_base, image_size;
    int image_relocatable, image_ring3, image_bsod;
    /* Current directory (KernelApi.cwd_set); empty means the user's home.
       Children inherit it; threads use their owner's. */
    char cwd[SDOS_CWD_MAX];
    void* view;                 /* x86, ring 3: its page tables (views.h) */
    usize window;               /* KernelApi.mem_window: what it has at 4 MiB, or 0 */
    struct EnvBlock* env;       /* its variables (kernel_env.h); 0: those of the system */
};

static struct KernelProcess* process_at(int slot) {
    return slot>=0&&slot<PROCESS_CAPACITY?task_data(slot+1,TASK_DATA_PROCESS):0;
}

static u32 g_heap_base = KERNEL_HEAP_BASE;
static u32 g_heap_size = KERNEL_HEAP_SIZE;
static u32 g_heap_more, g_heap_more_size;      /* a second region, for programs */
static void memory_copy(void* dst_ptr, const void* src_ptr, usize size);
#define HEAP_COPY(d, s, n) memory_copy((d), (s), (n))
#include "heap_core.h"
/* Programs have page tables of their own (x86/views.h): the kernel has to say what belongs to whom. */
#if defined(SDOS_X86_64) || defined(__i386__)
#define SDOS_VIEWS
#endif
#ifdef SDOS_VIEWS
#define UP_CHANGED(r, at, pages) paging_view_changed((r)->base + (usize)(at) * UP_PAGE, (usize)(pages) * UP_PAGE)
#define UP_IN_USE(r, at, pages) ring3_in_use((r)->base + (usize)(at) * UP_PAGE, (usize)(pages) * UP_PAGE)
#endif
#include "user_pages.h"
/* Owners below 0: memory that the kernel frees, but that the program -owner-1 may use (its image,
   stack, window), or every program. 0: for the kernel only. */
#define UP_EVERYONE ((int)0x80000000U)
#define UP_HELD(pid) ((pid) > 0 ? -(pid) - 1 : 0)

/* x86 splits the chosen region (i686 only with PAE, which all processors since 1995 have). The kernel heap (low part) is
   supervisor-only, so a ring 3 app cannot overwrite driver, file
   system or task memory through a stray pointer. The pages above it (g_user)
   hold everything CPL 3 code touches: app and library images, user stacks,
   app allocations (KernelApi.mem_alloc), window surfaces, syscall stubs.
   Kernel allocations fall back to them when their heap is full. Without PAE and
   on ARM all of this shares one heap. */
static struct Heap g_kheap;
/* x86: the memory of programs in whole pages with one owner each (user_pages.h), in
   the same three kinds of RAM as the heaps below: 0 the main region, 1 the second one
   below 4 GiB, then those above. What the kernel knows about them, programs cannot reach. */
#define USER_REGIONS (2U + HIGH_HEAPS)
#define HIGH_HEAPS 4U
static struct UserPages g_user[USER_REGIONS];
/* A second block of RAM below 4 GiB, which many computers have behind a
   reserved piece. It lies mostly above 2 GiB, out of reach of the 32-bit signed
   addresses in program images (kernel_api_image_alloc never uses it). Large
   data of programs goes there first and leaves the main region to the rest. */
static struct Heap g_xheap;
/* RAM above 4 GiB. Only large blocks of programs: drivers hand 32-bit addresses
   to their hardware, and on i686 (PAE) the address differs from the RAM's. */
static struct Heap g_high[HIGH_HEAPS];
#define HEAP_COUNT (2U + HIGH_HEAPS)
static struct Heap* heap_at(unsigned i) {
    return i == 0U ? &g_kheap : i == 1U ? &g_xheap : &g_high[i - 2U];
}
static const struct KernelExtApi* g_boot_map;
#define HEAP_LARGE (1024UL * 1024UL)
static int g_heaps_ready;
__attribute__((weak)) int paging_kernel_only(unsigned long start, unsigned long end);
__attribute__((weak)) int paging_map_ram(unsigned long address, unsigned long long physical, unsigned long size);
extern char remote_dbg_take_key(void) __attribute__((weak));   /* remote_dbg.c */
extern int remote_dbg_take_scan(void) __attribute__((weak));
void mouse_driver_usb_event(int dx,int dy,u8 buttons);
extern int remote_dbg_take_mouse(struct RemoteMouse* out) __attribute__((weak));
#define HEAP_SPLIT_ALIGN 0x200000UL
#define HEAP_MIB (1024UL * 1024UL)
static int user_region_start(struct UserPages* r, usize base, usize end) {
    base = (base + HEAP_SPLIT_ALIGN - 1U) & ~(HEAP_SPLIT_ALIGN - 1U); end &= ~(usize)(UP_PAGE - 1U);
    if (end <= base || up_start(r, base, end - base, HEAP_SPLIT_ALIGN)) return -1;
    if (!paging_kernel_only((unsigned long)base, (unsigned long)r->base)) return 0;
    r->count = 0;
    return -1;
}
static void high_heaps_init(void) {
    usize index = 0; unsigned count = 0;
    unsigned long long physical, size;
    if (!paging_map_ram) return;
#ifdef __i386__
    u32 window = 0, room = 0;
    if (!memory_high_ram(g_boot_map, &index, &physical, &size)) return;
    index = 0;
    memory_free_window(g_boot_map, pci_cfg_read_u32,&window, &room);
#endif
    while (count < HIGH_HEAPS && memory_high_ram(g_boot_map, &index, &physical, &size)) {
#ifdef __i386__
        if (size > room) size = room;
        unsigned long address = window;
        room -= (u32)size; window += (u32)size;
#else
        unsigned long address = (unsigned long)physical;
#endif
        if (size < 16U * HEAP_MIB || paging_map_ram(address, physical, (unsigned long)size)) continue;
        if (g_user[0].count) { if (!user_region_start(&g_user[2U + count], address, address + (usize)size)) count++; continue; }
        g_high[count].base = address; g_high[count].size = (usize)size;
        heap_initialize(&g_high[count++]);
    }
}
static void heaps_init(void) {
    if (g_heaps_ready) return;
    g_heaps_ready = 1;
    usize base = g_heap_base, end = (usize)g_heap_base + g_heap_size;
    usize kernel = g_heap_size / 4U;
    if (kernel < 16U * HEAP_MIB) kernel = 16U * HEAP_MIB;
    /* Programs cannot use this part, even when it is empty; the kernel can use theirs when it is full. */
    if (kernel > 128U * HEAP_MIB) kernel = 128U * HEAP_MIB;
    /* Protection works on 2 MiB pages: the kernel heap starts and ends on
       2 MiB boundaries (the < 2 MiB in front of it stays unused). */
    usize kbase = (base + HEAP_SPLIT_ALIGN - 1U) & ~(HEAP_SPLIT_ALIGN - 1U);
    usize split = (kbase + kernel + HEAP_SPLIT_ALIGN - 1U) & ~(HEAP_SPLIT_ALIGN - 1U);
    if (split + 16U * HEAP_MIB > end || !paging_kernel_only ||
        paging_kernel_only((unsigned long)kbase, (unsigned long)split) || user_region_start(&g_user[0], split, end)) {
        g_kheap.base = base; g_kheap.size = end - base;   /* one shared heap */
        g_xheap.base = g_heap_more; g_xheap.size = g_heap_more_size & ~(usize)(HEAP_ALIGNMENT - 1U);
        heap_initialize(&g_xheap); high_heaps_init();
        return;
    }
    g_kheap.base = kbase; g_kheap.size = split - kbase;
    if (g_heap_more_size) (void)user_region_start(&g_user[1], g_heap_more, (usize)g_heap_more + g_heap_more_size);
    high_heaps_init();
}
static struct UserPages* user_region(const void* pointer) {
    heaps_init();
    for (unsigned i = 0; i < USER_REGIONS; i++) if (up_contains(&g_user[i], pointer)) return &g_user[i];
    return 0;
}
/* Large data goes where nothing else can live, the scarce rest stays free. */
static void* program_alloc(usize size, int owner) {
    void* p = 0;
    if (size >= HEAP_LARGE) for (unsigned i = 1; !p && i < USER_REGIONS; i++) p = up_alloc(&g_user[i], size, owner);
    if (!p) p = up_alloc(&g_user[0], size, owner);
    return p || size >= HEAP_LARGE ? p : up_alloc(&g_user[1], size, owner);
}
static struct Heap* heap_of(const void* pointer) {
    heaps_init();
    for (unsigned i = 1; i < HEAP_COUNT; i++) if (heap_contains(heap_at(i), pointer)) return heap_at(i);
    return &g_kheap;
}

/* Mirrors paging_set_app_memory: UEFI relocates the i686 app slots. */
static u32 g_app_memory_base = HIBER_APP_MEMORY_ADDRESS;

#ifdef __i386__
static int g_isa_window;                       /* from the firmware's memory map */
int audio_isa_window_free(void) { return g_isa_window; }
#endif
void kernel_api_configure_heap(const struct KernelExtApi* boot) {
    if (boot && boot->app_memory_base) g_app_memory_base = boot->app_memory_base;
    if (!g_heaps_ready) {
        g_boot_map = boot;
        heap_choose_region(boot, &g_heap_base, &g_heap_size);
        heap_choose_region_from(boot, g_heap_base + g_heap_size, &g_heap_more, &g_heap_more_size);
    }
#ifdef __i386__
    g_isa_window = memory_is_ram(boot, AUDIO_ISA_WINDOW, AUDIO_ISA_WINDOW_END);
#else
    (void)memory_is_ram;
#endif
}

/* Boot MEMTEST must not overwrite relocated libraries, DMA buffers or heap
   metadata. Unallocated tail memory can still be tested before the reboot. */
void kernel_api_heap_live_range(u32* base, u32* end) {
    *base=g_heap_base; *end=g_heap_base;
    struct Heap* heaps[2]={&g_kheap,&g_xheap};
    for(int h=0;h<2;h++)for(struct HeapBlock* b=heaps[h]->first;b;b=b->next) {
        if(h==1&&!b->used&&!b->prev)continue;                  /* nothing in it yet */
        u32 limit=(u32)(usize)b+sizeof(*b)+(b->used?b->size:0U);
        if(limit>*end)*end=limit;
    }
    for(int h=0;h<2;h++) {
        const struct UserPages* r=&g_user[h];
        if(!r->count||(h==1&&r->free_pages==r->count))continue;
        if((u32)r->base>*end)*end=(u32)r->base;                /* the table in front of the pages */
        for(u32 at=0;at<r->count;at+=up_length(r,at)) {
            u32 limit=(u32)r->base+(at+up_length(r,at))*UP_PAGE;
            if(r->page[at].kind!=UP_FREE&&limit>*end)*end=limit;
        }
    }
    *end=(*end+4095U)&~4095U;
}

#define PS2_INPUT_DRAIN_LIMIT 256U

struct AcpiSdtHeader {
    char signature[4];
    u32 length;
    u8 revision;
    u8 checksum;
    char oem_id[6];
    char oem_table_id[8];
    u32 oem_revision;
    u32 creator_id;
    u32 creator_revision;
};

struct HiberSnapshotHeader {
    u32 magic;
    u32 version;
    u32 header_size;
    u32 snapshot_size;
    u32 process_bytes;
    u32 command_line_bytes;
    u32 app_memory_bytes;
    u32 framebuffer_bytes;
    u32 text_bytes;
    u32 checksum;
    u32 video_mode;
    u32 video_backend;
    u32 video_width;
    u32 video_height;
    u32 current_pid;
    u32 next_pid;
    u32 page_context;
    u32 cpu_eax;
    u32 cpu_ebx;
    u32 cpu_ecx;
    u32 cpu_edx;
    u32 cpu_esi;
    u32 cpu_edi;
    u32 cpu_ebp;
    u32 cpu_esp;
    u32 cpu_eip;
    u32 cpu_eflags;
    u32 cpu_cs;
    u32 cpu_cr3;
    u32 app_memory_base;
};

static char scancode_to_ascii(u8 scancode, int shift) {
    static const char base_map[128] = {
        0, 27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b', '\t',
        'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n', 0, 'a', 's',
        'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0, '\\', 'z', 'x', 'c', 'v',
        'b', 'n', 'm', ',', '.', '/', 0, '*', 0, ' ', 0
    };
    static const char shift_map[128] = {
        0, 27, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b', '\t',
        'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n', 0, 'A', 'S',
        'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0, '|', 'Z', 'X', 'C', 'V',
        'B', 'N', 'M', '<', '>', '?', 0, '*', 0, ' ', 0
    };

    if (scancode >= 128) {
        return 0;
    }

    return shift ? shift_map[scancode] : base_map[scancode];
}

static void halt_forever(void) {
    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}

static void string_copy(char* dst, const char* src, usize max_len) {
    usize i = 0;

    if (max_len == 0) {
        return;
    }

    if (!src) {
        dst[0] = 0;
        return;
    }

    while (src[i] && i + 1 < max_len) {
        dst[i] = src[i];
        i++;
    }

    dst[i] = 0;
}

static int string_fits(const char* s,usize max){usize n=0;while(n<max&&s[n])n++;return n<max;}

static int strings_equal(const char* a, const char* b) {
    usize i = 0;
    while (a[i] && b[i]) {
        if (a[i] != b[i]) {
            return 0;
        }
        i++;
    }
    return a[i] == 0 && b[i] == 0;
}

static char to_upper_ascii(char c) {
    if (c >= 'a' && c <= 'z') {
        return (char)(c - ('a' - 'A'));
    }
    return c;
}

static int strings_equal_ci(const char* a, const char* b) {
    while (*a && *b) {
        if (to_upper_ascii(*a) != to_upper_ascii(*b)) {
            return 0;
        }
        a++;
        b++;
    }
    return *a == 0 && *b == 0;
}

static void capture_append_char(char c) {
    struct Capture* capture=capture_at(task_current());
    if (!capture) {
        return;
    }

    if (capture->length + 1U < capture->capacity) {
        capture->data[capture->length++] = c;
    }
    capture->data[capture->length]=0;
}

static void kernel_api_print_impl(const char* s) {
    const char* p = s;

    if(!capture_at(task_current()) && pty_print(s))return;
    if(!capture_at(task_current()) && s && desktop_write(0)) {
        while(*s)desktop_write(*s++);
        return;
    }
    if (!capture_at(task_current())) {
        terminal_print(s ? s : "");
    }
    if (!capture_at(task_current()) || !s) {
        return;
    }
    while (*p) {
        capture_append_char(*p++);
    }
}

static void kernel_api_put_char_impl(char c) {
    if(!capture_at(task_current()) && pty_put_char(c))return;
    if(!capture_at(task_current()) && desktop_write(c))return;
    if (!capture_at(task_current())) {
        terminal_put_char(c);
    }
    if (capture_at(task_current())) {
        capture_append_char(c);
    }
}

static void kernel_api_clear_impl(void) {
    if(!pty_clear()&&!desktop_clear())terminal_clear();
}
static void api_set_color(u8 color){if(!pty_set_color(color))terminal_set_color(color);}
static u8 api_get_color(void){int color=pty_get_color();return color<0?terminal_get_color():(u8)color;}
/* Programs in a remote console must not take over the screen, keyboard or
   power of the computer somebody else may be sitting at. */
static int remote_refused(const char* what){
    if(!pty_active())return 0;
    (void)pty_print(what);(void)pty_print(": only available at the computer itself.\n");return 1;
}
extern int storage_placing(void) __attribute__((weak));
/* 1: not now, and the person knows why. */
static int power_refused(void){
    u32 uid,groups;
    if(storage_placing&&storage_placing()){
        kernel_api_print_impl("POWER: a partition is being moved. Without power its files would be lost, so the computer stays on until that is done.\n");return 1;
    }
    if(!pty_active()||(users_identity(&uid,&groups)&&(groups&1U)))return 0;
    (void)pty_print("POWER: administrators only.\n");return 1;
}
static void power_off(void);
extern int disk_lazy(int on) __attribute__((weak));
extern int fat32_data_hold(int on) __attribute__((weak));
extern void task_storage_eager(int on) __attribute__((weak));
static int api_fs_lazy_writes(int on){
    if(task_storage_eager)task_storage_eager(on==2);
    int held=fat32_data_hold&&(on==2||!on)?fat32_data_hold(on):0,rc=disk_lazy?disk_lazy(on!=0):-1;
    return !on&&held?-1:rc;
}
static void api_shutdown(void){if(!power_refused()){power_off();kernel_api_power_shutdown();}}
static void api_reboot(void){if(!power_refused()){(void)api_fs_lazy_writes(0);driver_shutdown_all();kernel_api_power_reboot();}}
static int api_thread_set_tls(void* base){
#ifdef SDOS_X86_64
    if((usize)base>>47)return -1;                /* not canonical: would fault here */
    (void)task_set_tls((usize)base);return 0;
#else
    (void)base;return -1;
#endif
}
static int api_thread_set_fault_handler(void (*handler)(struct CpuFault*)){
#ifdef SDOS_X86_64
    return ring3_set_fault_handler((usize)handler);
#else
    (void)handler;return -1;
#endif
}
static int api_thread_set_syscall_handler(void (*handler)(void)){
#ifdef SDOS_X86_64
    return ring3_set_syscall_handler((usize)handler);
#else
    (void)handler;return -1;
#endif
}
static int kernel_api_mem_protect(void* address,usize size,u32 mode);
static int kernel_api_mem_give(void* memory,int pid);
static void* api_mem_reserve(usize size,usize align){
#ifdef SDOS_X86_64
    return g_current_pid>0?paging_reserve(g_current_pid,size,align):0;
#else
    (void)size;(void)align;return 0;
#endif
}
static int api_mem_alias(void* address,void* memory,usize size){
#ifdef SDOS_X86_64
    return ring3_in_use((usize)address,size)?-1:paging_reserve_alias(g_current_pid,address,memory,size);
#else
    (void)address;(void)memory;(void)size;return -1;
#endif
}
static int api_mem_present(const void* address,usize size,usize* run){
#ifdef SDOS_X86_64
    return run?paging_reserve_present(g_current_pid,address,size,run):-1;
#else
    (void)address;(void)size;(void)run;return -1;
#endif
}
static int api_mem_release(void* address,usize size,u32 mode){
#ifdef SDOS_X86_64
    /* Not under a call of another thread that still uses it. */
    return mode>MEM_RELEASE_ADDRESSES||ring3_in_use((usize)address,size)?-1:paging_reserve_change(g_current_pid,address,size,mode==MEM_RELEASE_ADDRESSES);
#else
    (void)address;(void)size;(void)mode;return -1;
#endif
}
static int api_env_control(u32 operation,void* request,usize size);
extern int kernel_api_lib_flags(int handle);
int kernel_api_lib_checked(const char* path,int handle){
    if(handle<=0||users_run_allowed(path,!(kernel_api_lib_flags(handle)&KLIB_FLAG_RING3)))return handle;
    kernel_api_lib_close(handle);return -8;
}
static void env_drop(struct EnvBlock* e);
static int find_process_slot_by_pid(int pid);
static void* kernel_api_owned_alloc(usize size,int owner);
static int api_mem_window(void){
#ifdef SDOS_X86_64
    int slot=find_process_slot_by_pid(g_current_pid);
    if(slot<0)return -1;
    if(process_at(slot)->window)return 0;
    usize raw=(usize)kernel_api_owned_alloc(0x600000U,g_current_pid);   /* 4 MiB on a border of 2 MiB; freed with the process */
    if(!raw)return -1;
    usize at=(raw+0x1fffffU)&~(usize)0x1fffffU;
    for(usize i=0;i<0x400000U/sizeof(usize);i++)((usize*)at)[i]=0;
    process_at(slot)->window=at;paging_window(at);
    return 0;
#else
    return -1;
#endif
}
/* No task switch can happen between the look at *word and the sleep. */
static int api_thread_wait(const volatile u32* word,u32 value,u32 timeout_ms){
    if(word&&*word!=value)return 2;
    if(!timeout_ms)return 1;
    net_background_poll();
    return task_wait((usize)word,(u32)g_current_pid,timeout_ms);
}
static int api_fs_write_area(const char* path,usize offset,const void* data,usize size){
    if(!path||strings_equal(path,"/dev/zero")||strings_equal(path,"/dev/urandom"))return -1;
    return fat32_write_area(path,offset,data,size);
}
static int api_thread_wake(const volatile u32* word,int count){return task_wake((usize)word,(u32)g_current_pid,count);}
static int api_semireboot(u32 flags){return power_refused()?-1:kernel_api_power_semireboot(flags);}
static void api_suspend(void){if(!remote_refused("SUSPEND")&&!power_refused())kernel_api_power_suspend();}
static void api_hibernate(void){if(!remote_refused("HIBERNATE")&&!power_refused())kernel_api_power_hibernate();}
static int api_video_mode(int mode){return remote_refused("Graphics")?-1:kernel_api_video_set_mode(mode);}
static int api_video_mode_ex(int mode,int w,int h){return remote_refused("Graphics")?-1:kernel_api_video_set_mode_ex(mode,w,h);}
static int api_desktop_start(int enabled){return remote_refused("The desktop")?-1:desktop_start(enabled);}
static int api_window_surface(struct GuiSurface* out){return remote_refused("Windows")?-1:desktop_surface(out);}
static int api_pty_control(u32 operation,void* request,usize size){
    static int loaded;
    /* Who has a console of its own reads and answers what is asked there. SDOSAppBox asks a person. */
    if(operation==PTY_OPEN&&users_owner(task_uid(task_current()))!=task_uid(task_current()))return -1;
    if(!loaded){if(kernel_module_load("PTY",terminal_print))return -1;loaded=1;}
    return pty_control(operation,request,size);
}

static void path_join(char* out, usize out_size, const char* left, const char* right) {
    usize n = 0;

    if (out_size == 0) {
        return;
    }

    out[0] = 0;
    while (*left && n + 1 < out_size) {
        out[n++] = *left++;
    }
    if (n + 1 < out_size && n > 0 && out[n - 1] != '/') {
        out[n++] = '/';
    }
    while (*right && n + 1 < out_size) {
        out[n++] = *right++;
    }
    out[n] = 0;
}

static void derive_gpu_name_from_file(const char* file_name, char* out, usize out_size) {
    usize i = 0;
    usize n = 0;

    if (out_size == 0) {
        return;
    }

    while (file_name[i] && file_name[i] != '.' && n + 1 < out_size) {
        char c = to_upper_ascii(file_name[i]);
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-') {
            out[n++] = c;
        } else {
            out[n++] = '_';
        }
        i++;
    }

    if (n == 0) {
        out[n++] = 'G';
        if (n + 1 < out_size) out[n++] = 'P';
        if (n + 1 < out_size) out[n++] = 'U';
    }
    out[n] = 0;
}

static int display_add_driver(const char* name, const char* driver_path, int available, int is_builtin, int backend) {
    usize i;
    struct KernelDisplayDriver* drv;

    if (g_display_driver_count >= MAX_DISPLAY_DRIVERS || !name || name[0] == 0) {
        return -1;
    }

    for (i = 0; i < g_display_driver_count; i++) {
        if (strings_equal_ci(g_display_drivers[i].name, name)) {
            if (driver_path && driver_path[0]) {
                string_copy(g_display_drivers[i].driver_path, driver_path, sizeof(g_display_drivers[i].driver_path));
            }
            g_display_drivers[i].available = available;
            g_display_drivers[i].is_builtin = is_builtin;
            g_display_drivers[i].backend = backend;
            return (int)i;
        }
    }

    drv = &g_display_drivers[g_display_driver_count];
    string_copy(drv->name, name, sizeof(drv->name));
    if (driver_path) {
        string_copy(drv->driver_path, driver_path, sizeof(drv->driver_path));
    } else {
        drv->driver_path[0] = 0;
    }
    drv->active = 0;
    drv->available = available;
    drv->is_builtin = is_builtin;
    drv->backend = backend;
    g_display_driver_count++;
    return (int)(g_display_driver_count - 1U);
}

static int display_find_driver_index(const char* name) {
    usize i;
    if (!name || name[0] == 0) {
        return -1;
    }
    for (i = 0; i < g_display_driver_count; i++) {
        if (strings_equal_ci(g_display_drivers[i].name, name) ||
            strings_equal_ci(g_display_drivers[i].driver_path, name)) {
            return (int)i;
        }
    }
    return -1;
}

static int display_surface_can_switch(const char* path);
static int display_set_active_index(int index) {
    usize i;

    if (index < 0 || (usize)index >= g_display_driver_count) {
        return -1;
    }
    if(!g_display_drivers[index].available ||
       (boot_video_valid() && g_display_drivers[index].backend!=VIDEO_BACKEND_FRAMEBUFFER)) return -1;
    if(!display_surface_can_switch(g_display_drivers[index].driver_path))return -1;

    for (i = 0; i < g_display_driver_count; i++) {
        g_display_drivers[i].active = 0;
    }
    g_display_drivers[index].active = 1;
    return 0;
}

static int display_get_active_index(void) {
    usize i;
    for (i = 0; i < g_display_driver_count; i++) {
        if (g_display_drivers[i].active) {
            return (int)i;
        }
    }
    return -1;
}

static int display_backend_from_driver_name(const char* name) {
    if (!name) {
        return VIDEO_BACKEND_VGA;
    }
    if (strings_equal_ci(name, "QEMU") ||
        strings_equal_ci(name, "QEMU_STD") ||
        strings_equal_ci(name, "STDVGA") ||
        strings_equal_ci(name, "STD")) {
        return VIDEO_BACKEND_BGA;
    }
    if (strings_equal_ci(name, "VBE") ||
        strings_equal_ci(name, "BGA") ||
        strings_equal_ci(name, "BOCHS") ||
        strings_equal_ci(name, "BOCHSVBE")) {
        return VIDEO_BACKEND_BGA;
    }
    return VIDEO_BACKEND_VGA;
}

static void display_sync_active_backend(void) {
    int active = display_get_active_index();
    if (active < 0) {
        g_video_backend = VIDEO_BACKEND_VGA;
        return;
    }
    g_video_backend = g_display_drivers[active].backend;
}

static int display_normalize_backend(int backend) {
    if(backend==VIDEO_BACKEND_FRAMEBUFFER) return backend;
    if(backend==VIDEO_BACKEND_VGA640) return backend;
    if (backend == VIDEO_BACKEND_BGA) {
        return VIDEO_BACKEND_BGA;
    }
    return VIDEO_BACKEND_VGA;
}

static void memory_clear(void* dst_ptr,usize size);
#include "primary_display.h"

static int display_probe_driver_library(const char* path, int fallback_backend, int* out_backend) {
    int handle;
    display_driver_int_fn_t api_version;
    display_driver_int_fn_t probe;
    display_driver_int_fn_t backend;
    int available = 0;

    if (out_backend) {
        *out_backend = fallback_backend;
    }

    handle = kernel_api_lib_open(path);
    if (handle <= 0) {
        return 0;
    }

    api_version = (display_driver_int_fn_t)kernel_api_lib_get_export(handle, "display_driver_api");
    probe = (display_driver_int_fn_t)kernel_api_lib_get_export(handle, "display_probe");
    backend = (display_driver_int_fn_t)kernel_api_lib_get_export(handle, "display_backend");
    if (api_version && api_version() == 1 && probe) {
        available = probe() ? 1 : 0;
        if (backend && out_backend) {
            *out_backend = display_normalize_backend(backend());
        }
    }

    (void)kernel_api_lib_close(handle);
    return available;
}

void kernel_api_display_refresh(void) {
    char previous_active[GPU_NAME_MAX];
    int had_active = 0;
    usize i;

    if (g_display_initialized) {
        for (i = 0; i < g_display_driver_count; i++) {
            if (g_display_drivers[i].active) {
                string_copy(previous_active, g_display_drivers[i].name, sizeof(previous_active));
                had_active = 1;
                break;
            }
        }
    }

    g_display_driver_count = 0;

    {
        usize idx = 0;
        struct FsDirEntry entry;
        while (fat32_list_dir(DISPLAY_DRIVERS_DIR, idx, &entry) != 0) {
            if (!entry.is_directory) {
                char path[GPU_DRIVER_PATH_MAX];
                char name[GPU_NAME_MAX];
                int backend;
                int available;
                derive_gpu_name_from_file(entry.name, name, sizeof(name));
                path_join(path, sizeof(path), DISPLAY_DRIVERS_DIR, entry.name);
                backend = display_backend_from_driver_name(name);
                available = display_probe_driver_library(path, backend, &backend);
                display_add_driver(name, path, available, 0, backend);
            }
            idx++;
            if (g_display_driver_count >= MAX_DISPLAY_DRIVERS) {
                break;
            }
        }
    }

    if (g_display_driver_count == 0) {
        display_add_driver("VGA_SAFE", "[builtin:vga]", 1, 1, VIDEO_BACKEND_VGA);
    }

    g_display_initialized = 1;

    if (had_active) {
        int prev = display_find_driver_index(previous_active);
        if (prev >= 0) {
            (void)display_set_active_index(prev);
            display_sync_active_backend();
            (void)display_surface_prepare();
            return;
        }
    }

    {
        int qemu_std = display_find_driver_index("QEMU_STD");
        int intel = display_find_driver_index("INTEL");
        int vbe = display_find_driver_index("VBE");
        int vga = display_find_driver_index("VGA");
        int vga640 = display_find_driver_index("VGA640");
        int vga_safe = display_find_driver_index("VGA_SAFE");
        if(boot_video_valid() && intel>=0 && g_display_drivers[intel].available) {
            (void)display_set_active_index(intel);
        } else if(boot_video_valid() && vbe>=0 && g_display_drivers[vbe].available) {
            (void)display_set_active_index(vbe);
        } else if (qemu_std >= 0 && g_display_drivers[qemu_std].available) {
            (void)display_set_active_index(qemu_std);
        } else if (vbe >= 0 && g_display_drivers[vbe].available) {
            (void)display_set_active_index(vbe);
        } else if (vga640 >= 0 && g_display_drivers[vga640].available) {
            (void)display_set_active_index(vga640);
        } else if (vga >= 0 && g_display_drivers[vga].available) {
            (void)display_set_active_index(vga);
        } else if (vga_safe >= 0 && g_display_drivers[vga_safe].available) {
            (void)display_set_active_index(vga_safe);
        } else if (g_display_driver_count > 0) {
            (void)display_set_active_index(0);
        }
    }

    display_sync_active_backend();
    (void)display_surface_prepare();
}

usize kernel_api_display_get_count(void) {
    if (!g_display_initialized) {
        kernel_api_display_refresh();
    }
    return g_display_driver_count;
}

int kernel_api_display_get_info(usize index, struct DisplayAdapterInfo* out_info) {
    if (!out_info) {
        return -1;
    }

    if (!g_display_initialized) {
        kernel_api_display_refresh();
    }

    if (index >= g_display_driver_count) {
        return -1;
    }

    string_copy(out_info->name, g_display_drivers[index].name, sizeof(out_info->name));
    string_copy(out_info->driver_path, g_display_drivers[index].driver_path, sizeof(out_info->driver_path));
    out_info->active = g_display_drivers[index].active;
    out_info->available = g_display_drivers[index].available;
    out_info->is_builtin = g_display_drivers[index].is_builtin;
    return 0;
}

int kernel_api_display_set_active(const char* name) {
    int index;

    if (!g_display_initialized) {
        kernel_api_display_refresh();
    }

    index = display_find_driver_index(name);
    if (index < 0) {
        return -1;
    }
    if (!g_display_drivers[index].available) {
        return -2;
    }

    int previous=display_get_active_index();
    if (display_set_active_index(index) != 0) {
        return -1;
    }
    display_sync_active_backend();
    if(display_surface_prepare()) {
        if(previous>=0)(void)display_set_active_index(previous);
        display_sync_active_backend();return -1;
    }
    return 0;
}

static void display_force_vga_active(void) {
    int vga = display_find_driver_index("VGA");
    if (vga < 0) {
        vga = display_find_driver_index("VGA_SAFE");
    }
    if (vga >= 0) {
        (void)display_set_active_index(vga);
    }
    g_video_backend = VIDEO_BACKEND_VGA;
    g_bga_lfb_addr = 0;
}

static int gpu_find_driver_index(const char* name) {
    usize i;
    if (!name || !name[0]) return -1;
    for (i = 0U; i < g_gpu_driver_count; i++) {
        if (strings_equal_ci(g_gpu_drivers[i].name, name) ||
            strings_equal_ci(g_gpu_drivers[i].driver_path, name)) return (int)i;
    }
    return -1;
}

static void gpu_set_active_index(int index) {
    usize i;
    for (i = 0U; i < g_gpu_driver_count; i++) g_gpu_drivers[i].active = 0;
    if (index >= 0 && (usize)index < g_gpu_driver_count) {
        g_gpu_drivers[index].active = 1;
    }
}

static int gpu_get_active_index(void) {
    usize i;
    for (i = 0U; i < g_gpu_driver_count; i++) {
        if (g_gpu_drivers[i].active) return (int)i;
    }
    return -1;
}

static void gpu_release_drivers(void) {
    usize i;
    for (i = 0U; i < g_gpu_driver_count; i++) {
        if (g_gpu_drivers[i].handle > 0) {
            (void)kernel_api_lib_close(g_gpu_drivers[i].handle);
            g_gpu_drivers[i].handle = -1;
        }
    }
}

static int gpu_add_driver(const char* name, const char* path, int available,
                          int is_builtin, int handle,
                          gpu_blit_rect_fn_t blit_rect,
                          gpu_fill_rect_fn_t fill_rect) {
    struct KernelGpuDriver* driver;
    if (!name || !name[0] || g_gpu_driver_count >= MAX_GPU_ACCEL_DRIVERS) {
        if (handle > 0) (void)kernel_api_lib_close(handle);
        return -1;
    }
    driver = &g_gpu_drivers[g_gpu_driver_count++];
    string_copy(driver->name, name, sizeof(driver->name));
    string_copy(driver->driver_path, path ? path : "", sizeof(driver->driver_path));
    driver->active = 0;
    driver->available = available;
    driver->is_builtin = is_builtin;
    driver->handle = handle;
    driver->blit_rect = blit_rect;
    driver->fill_rect = fill_rect;
    return (int)(g_gpu_driver_count - 1U);
}

static void gpu_load_driver(const char* name, const char* path) {
    int handle;
    gpu_driver_int_fn_t api_version;
    gpu_driver_int_fn_t probe;
    gpu_blit_rect_fn_t blit_rect;
    gpu_fill_rect_fn_t fill_rect;
    int available = 0;
    handle = kernel_api_lib_open(path);
    if (handle <= 0) {
        (void)gpu_add_driver(name, path, 0, 0, -1, 0, 0);
        return;
    }
    api_version = (gpu_driver_int_fn_t)kernel_api_lib_get_export(handle,
                                                                  "gpu_driver_api");
    probe = (gpu_driver_int_fn_t)kernel_api_lib_get_export(handle, "gpu_probe");
    blit_rect = (gpu_blit_rect_fn_t)kernel_api_lib_get_export(handle,
                                                               "gpu_blit_rect");
    fill_rect = (gpu_fill_rect_fn_t)kernel_api_lib_get_export(handle,
                                                               "gpu_fill_rect");
    if (api_version && probe) {
        int version=api_version();
        int status=(version==1 || version==2)?probe():0;
        available=blit_rect && fill_rect && ((version==1 && status>0) || (version==2 && status==2));
    }
    if (!available) {
        (void)kernel_api_lib_close(handle);
        handle = -1;
        blit_rect = 0;
        fill_rect = 0;
    }
    (void)gpu_add_driver(name, path, available, 0, handle, blit_rect, fill_rect);
}

void kernel_api_gpu_refresh(void) {
    char previous_active[GPU_NAME_MAX];
    int had_active = 0;
    usize index;
    if (g_gpu_initialized) {
        int active = gpu_get_active_index();
        if (active >= 0) {
            string_copy(previous_active, g_gpu_drivers[active].name,
                        sizeof(previous_active));
            had_active = 1;
        }
        gpu_release_drivers();
    }
    g_gpu_driver_count = 0U;
    index = 0U;
    for (;;) {
        struct FsDirEntry entry;
        char path[GPU_DRIVER_PATH_MAX];
        char name[GPU_NAME_MAX];
        if (fat32_list_dir(GPU_ACCEL_DRIVERS_DIR, index++, &entry) == 0) break;
        if (entry.is_directory) continue;
        derive_gpu_name_from_file(entry.name, name, sizeof(name));
        path_join(path, sizeof(path), GPU_ACCEL_DRIVERS_DIR, entry.name);
        gpu_load_driver(name, path);
        if (g_gpu_driver_count >= MAX_GPU_ACCEL_DRIVERS - 1U) break;
    }
    (void)gpu_add_driver("SOFTWARE", "[builtin:software]", 1, 1, -1, 0, 0);
    g_gpu_initialized = 1;
    if (had_active) {
        int previous = gpu_find_driver_index(previous_active);
        if (previous >= 0 && g_gpu_drivers[previous].available &&
            !g_gpu_drivers[previous].is_builtin) {
            gpu_set_active_index(previous);
            return;
        }
    }
    {
        int fast = gpu_find_driver_index("QEMU_FAST");
        int software = gpu_find_driver_index("SOFTWARE");
        if (fast < 0 || !g_gpu_drivers[fast].available) {
            usize i;
            fast = -1;
            for (i = 0U; i < g_gpu_driver_count; i++) {
                if (g_gpu_drivers[i].available &&
                    !g_gpu_drivers[i].is_builtin) {
                    fast = (int)i;
                    break;
                }
            }
        }
        gpu_set_active_index(fast >= 0 ? fast : software);
    }
}

usize kernel_api_gpu_get_count(void) {
    if (!g_gpu_initialized) kernel_api_gpu_refresh();
    return g_gpu_driver_count;
}

int kernel_api_gpu_get_info(usize index, struct GpuInfo* out_info) {
    if (!out_info) return -1;
    if (!g_gpu_initialized) kernel_api_gpu_refresh();
    if (index >= g_gpu_driver_count) return -1;
    string_copy(out_info->name, g_gpu_drivers[index].name, sizeof(out_info->name));
    string_copy(out_info->driver_path, g_gpu_drivers[index].driver_path,
                sizeof(out_info->driver_path));
    out_info->active = g_gpu_drivers[index].active;
    out_info->available = g_gpu_drivers[index].available;
    out_info->is_builtin = g_gpu_drivers[index].is_builtin;
    return 0;
}

int kernel_api_gpu_set_active(const char* name) {
    int index;
    if (!g_gpu_initialized) kernel_api_gpu_refresh();
    index = gpu_find_driver_index(name);
    if (index < 0) return -1;
    if (!g_gpu_drivers[index].available) return -2;
    gpu_set_active_index(index);
    return 0;
}

static struct KernelGpuDriver* gpu_active_driver(void) {
    int active;
    if(video_uses_surface()) return 0;
    if (!g_gpu_initialized) kernel_api_gpu_refresh();
    active = gpu_get_active_index();
    return active >= 0 ? &g_gpu_drivers[active] : 0;
}

static u32 checksum_bytes(const u8* data, usize size) {
    usize i;
    u32 sum = 0;

    for (i = 0; i < size; i++) {
        sum = (sum << 5) - sum + (u32)data[i];
    }

    return sum;
}

void task_reap_resources(void) {
    for(int id=1;id<task_capacity();id++) {
        struct KernelProcess* p=process_at(id-1);
        if(!p||p->used||id==task_current()||task_live(id))continue;
        void* stack=p->stack;p->stack=0;
        guarded_stack_free(stack);
        paging_release_context(id);
    }
}

static int alloc_process_slot(void) {
    task_reap_resources();
    for(;;) {
        for(int id=1;id<task_capacity();id++) {
            struct KernelProcess* p=process_at(id-1);
            if(id==task_current()||task_live(id)||(p&&p->used))continue;
            if(!p) {
                p=kernel_api_table_alloc(sizeof(*p));if(!p)return -1;
                *p=(struct KernelProcess){0};
                if(task_set_data(id,TASK_DATA_PROCESS,p)){kernel_api_mem_free(p);return -1;}
            }
            /* Reserve before any helper can yield; no second spawn may reuse it. */
            p->used=1;return id-1;
        }
        if(task_reserve(task_capacity()))return -1;
    }
}

static int find_process_slot_by_pid(int pid) {
    if(pid<=0)return -1;
    for(int i=0;i<PROCESS_CAPACITY;i++) {
        struct KernelProcess* p=process_at(i);
        if(p&&p->used&&p->pid==pid)return i;
    }
    return -1;
}

static int is_terminal_path(const char* path) {
    return strings_equal(path, TERMINAL_APP_PATH);
}

static int strings_equal_n(const char* a, const char* b, usize max_len) {
    usize i;
    for (i = 0; i < max_len; i++) {
        if (a[i] != b[i]) {
            return 0;
        }
        if (a[i] == 0) {
            return 1;
        }
    }
    return 1;
}

static u16 read_u16le(const u8* p) {
    return (u16)(p[0] | ((u16)p[1] << 8));
}

static u32 read_u32le(const u8* p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static void write_u32le(u8* p, u32 value) {
    p[0] = (u8)(value & 0xFFU);
    p[1] = (u8)((value >> 8) & 0xFFU);
    p[2] = (u8)((value >> 16) & 0xFFU);
    p[3] = (u8)((value >> 24) & 0xFFU);
}

static int memeq8(const u8* a, const char* b, usize len) {
    usize i;
    for (i = 0; i < len; i++) {
        if (a[i] != (u8)b[i]) {
            return 0;
        }
    }
    return 1;
}

static int acpi_checksum_ok(const u8* p, usize len) {
    usize i;
    u8 sum = 0;
    for (i = 0; i < len; i++) {
        sum = (u8)(sum + p[i]);
    }
    return sum == 0;
}

static const u8* acpi_find_rsdp(void) {
    u16 ebda_seg = *(const volatile u16*)(usize)0x40EU;
    u32 ebda = ((u32)ebda_seg) << 4;
    u32 addr;

    if (ebda >= 0x80000U && ebda < 0xA0000U) {
        for (addr = ebda; addr < ebda + 1024U; addr += 16U) {
            const u8* p = (const u8*)(usize)addr;
            if (memeq8(p, "RSD PTR ", 8) && acpi_checksum_ok(p, 20U)) {
                return p;
            }
        }
    }

    for (addr = 0xE0000U; addr < 0x100000U; addr += 16U) {
        const u8* p = (const u8*)(usize)addr;
        if (memeq8(p, "RSD PTR ", 8) && acpi_checksum_ok(p, 20U)) {
            return p;
        }
    }

    return 0;
}

static int acpi_table_has_s3(const struct AcpiSdtHeader* dsdt) {
    const u8* p;
    usize i;
    usize len;

    if (!dsdt || dsdt->length < sizeof(struct AcpiSdtHeader)) {
        return 0;
    }

    p = (const u8*)dsdt;
    len = dsdt->length;
    for (i = sizeof(struct AcpiSdtHeader); i + 4 <= len; i++) {
        if (p[i] == '_' && p[i + 1] == 'S' && p[i + 2] == '3' && p[i + 3] == '_') {
            return 1;
        }
    }

    return 0;
}

static void acpi_probe_once(void) {
    const u8* rsdp;
    u32 rsdt_addr;
    const struct AcpiSdtHeader* rsdt;
    usize entries;
    usize i;
    const struct AcpiSdtHeader* fadt = 0;

    if (g_acpi_scanned) {
        return;
    }
    g_acpi_scanned = 1;

    rsdp = acpi_find_rsdp();
    if (!rsdp) {
        return;
    }

    rsdt_addr = read_u32le(rsdp + 16);
    if (rsdt_addr == 0) {
        return;
    }
    if (rsdt_addr >= LOWMEM_MAPPED_LIMIT) {
        return;
    }

    rsdt = (const struct AcpiSdtHeader*)(usize)rsdt_addr;
    if (rsdt->length < sizeof(struct AcpiSdtHeader)) {
        return;
    }
    if (rsdt_addr + rsdt->length > LOWMEM_MAPPED_LIMIT) {
        return;
    }
    if (!acpi_checksum_ok((const u8*)rsdt, rsdt->length)) {
        return;
    }

    entries = (rsdt->length - sizeof(struct AcpiSdtHeader)) / 4U;
    g_acpi_present = 1;

    for (i = 0; i < entries; i++) {
        u32 tbl_addr = read_u32le(((const u8*)rsdt) + sizeof(struct AcpiSdtHeader) + i * 4U);
        const struct AcpiSdtHeader* tbl = (const struct AcpiSdtHeader*)(usize)tbl_addr;

        if (tbl_addr == 0 || tbl_addr >= LOWMEM_MAPPED_LIMIT) {
            continue;
        }
        if (!tbl || tbl->length < sizeof(struct AcpiSdtHeader)) {
            continue;
        }
        if (tbl_addr + tbl->length > LOWMEM_MAPPED_LIMIT) {
            continue;
        }
        if (!acpi_checksum_ok((const u8*)tbl, tbl->length)) {
            continue;
        }
        if (memeq8((const u8*)tbl->signature, "FACP", 4)) {
            fadt = tbl;
            break;
        }
    }

    if (fadt) {
        u32 dsdt_addr = read_u32le(((const u8*)fadt) + 40U);
        const struct AcpiSdtHeader* dsdt = (const struct AcpiSdtHeader*)(usize)dsdt_addr;
        if (dsdt_addr == 0 || dsdt_addr >= LOWMEM_MAPPED_LIMIT) {
            return;
        }
        if (dsdt && dsdt->length >= sizeof(struct AcpiSdtHeader) &&
            dsdt_addr + dsdt->length <= LOWMEM_MAPPED_LIMIT &&
            acpi_checksum_ok((const u8*)dsdt, dsdt->length) &&
            memeq8((const u8*)dsdt->signature, "DSDT", 4)) {
            g_acpi_s3_supported = acpi_table_has_s3(dsdt);
        }
    }
}

/* A table that lies completely below 4 GiB and is intact, or 0. */
static const struct AcpiSdtHeader* acpi_table_at(unsigned long long address) {
    const struct AcpiSdtHeader* t = (const struct AcpiSdtHeader*)(usize)address;
    if (address < 0x1000U || address > 0xfffff000ULL || t->length < sizeof(*t) ||
        t->length > 0x1000000U || t->length > 0x100000000ULL - address) return 0;
    return acpi_checksum_ok((const u8*)t, t->length) ? t : 0;
}
/* Only where all memory below 4 GiB is mapped (x86_64). */
const void* kernel_api_acpi_table(const char signature[4]) {
    const u8* rsdp = acpi_find_rsdp();
    if (!rsdp) return 0;
    usize step = 4U;
    const struct AcpiSdtHeader* list = acpi_table_at(read_u32le(rsdp + 16));
    if (!list && rsdp[15] >= 2U) {
        list = acpi_table_at(read_u32le(rsdp + 24) | (unsigned long long)read_u32le(rsdp + 28) << 32);
        step = 8U;
    }
    if (!list) return 0;
    for (usize i = sizeof(*list); i + step <= list->length; i += step) {
        const u8* entry = (const u8*)list + i;
        unsigned long long address = read_u32le(entry);
        if (step == 8U) address |= (unsigned long long)read_u32le(entry + 4) << 32;
        const struct AcpiSdtHeader* t = acpi_table_at(address);
        if (t && memeq8((const u8*)t->signature, signature, 4)) return t;
    }
    return 0;
}

static void memory_copy(void* dst_ptr, const void* src_ptr, usize size) {
    u8* dst = (u8*)dst_ptr;
    const u8* src = (const u8*)src_ptr;
    usize i;

    for (i = 0; i < size; i++) {
        dst[i] = src[i];
    }
}

static void memory_clear(void* dst_ptr, usize size) {
    u8* dst = (u8*)dst_ptr;
    usize i;

    for (i = 0; i < size; i++) {
        dst[i] = 0;
    }
}

static void reset_keyboard_parser_state(void) {
    keyboard_reset(&g_keyboard);
    g_keyboard_owner = -1;
    g_kbd_shift = 0;
    g_kbd_ctrl = 0;
    g_kbd_extended = 0;
    g_pending_key = 0;
    mouse_driver_reset_parser();
}

static int launch_binary_internal(const char* path, const char* args, int reload_terminal_after_return, int pid_for_run);
static void threads_stop(int owner,int first_pid);
int kernel_api_proc_spawn(const char* path, const char* args, int background);
#include "crash_report.h"
static void run_one_background_process(void);

static u8 bin_to_bcd(u8 v) {
    return (u8)(((v / 10U) << 4) | (v % 10U));
}

static char decode_keyboard_scancode(u8 scancode) {
    char c;
    int held = g_keyboard.held[sd_key_scancode('r')];
    keyboard_feed(&g_keyboard, scancode);
    if (!held && g_keyboard.held[sd_key_scancode('r')] && desktop_active()) {
        u32 with = keyboard_modifiers(&g_keyboard);
        if (with & 0xC0U && with & 3U && !(with & 0x300U)) {          /* SDL: Ctrl, Shift, not Alt */
            desktop_hotkey();
            return 0;
        }
    }
    if (g_keyboard_owner >= 0) return 0;

    if (scancode == 0xE0) {
        g_kbd_extended = 1;
        return 0;
    }

    if (g_kbd_extended) {
        g_kbd_extended = 0;

        if (scancode == 0x1D) {
            g_kbd_ctrl = 1;
            return 0;
        }
        if (scancode == 0x9D) {
            g_kbd_ctrl = 0;
            return 0;
        }

        if ((scancode & 0x80U) != 0U) {
            return 0;
        }

        if (scancode == 0x48) {
            return KEY_UP;
        }
        if (scancode == 0x50) {
            return KEY_DOWN;
        }
        if (scancode == 0x4B) {
            return KEY_LEFT;
        }
        if (scancode == 0x4D) {
            return KEY_RIGHT;
        }

        return 0;
    }

    if (scancode == 0x2A || scancode == 0x36) {
        g_kbd_shift = 1;
        return 0;
    }

    if (scancode == 0xAA || scancode == 0xB6) {
        g_kbd_shift = 0;
        return 0;
    }

    if (scancode == 0x1D) {
        g_kbd_ctrl = 1;
        return 0;
    }

    if (scancode == 0x9D) {
        g_kbd_ctrl = 0;
        return 0;
    }

    if ((scancode & 0x80U) != 0U) {
        return 0;
    }

    c = scancode_to_ascii(scancode, g_kbd_shift);
    if (g_kbd_ctrl && c >= 'a' && c <= 'z') {
        return (char)(c - 'a' + 1);
    }
    if (g_kbd_ctrl && c >= 'A' && c <= 'Z') {
        return (char)(c - 'A' + 1);
    }
    return c;
}

static char poll_input_once(void) {
    u8 status;
    u8 data;
    int input_kind;

    input_kind = mouse_driver_read_input(&status, &data);
    if (input_kind != MOUSE_INPUT_KEYBOARD) {
        return 0;
    }

    if ((status & 0xC0U) != 0U) {
        return 0;
    }

    return decode_keyboard_scancode(data);
}

/* One round of a loop that waits for something without a wake-up: input, network and
   the other tasks get their turn, then this task sleeps. */
static void wait_round(u32 ms) {kernel_api_yield();task_park(ms);}
static char api_read_char_impl(void) {
    char c;
    while(!(c=kernel_api_read_char_nonblock()))task_park(2);
    return c;
}

static void keyboard_drain(void) {
    if(remote_dbg_take_scan)for(int c;(c=remote_dbg_take_scan())>=0;)(void)decode_keyboard_scancode((u8)c);
    /* Same shared router as text and mouse input (i8042 and USB), never competing reads. */
    for (int i=0;i<PS2_INPUT_DRAIN_LIMIT;i++) {
        if (!mouse_driver_input_waiting(1)) break;
        (void)poll_input_once();
    }
}
static int api_keyboard_capture(int enabled) {
    if (enabled && pty_active()) return -1;
    if (g_keyboard_owner >= 0 && g_keyboard_owner != g_current_pid) return -1;
    if (enabled && g_keyboard_owner == g_current_pid) return 0;
    g_pending_key=0;
    g_kbd_shift=g_kbd_ctrl=g_kbd_extended=0;
    keyboard_reset(&g_keyboard);
    g_keyboard_owner=enabled?g_current_pid:-1;
    return 0;
}
static int api_keyboard_read_event(struct KeyboardEvent* event) {
    if (g_keyboard_owner != g_current_pid || !event) return -1;
    keyboard_drain();
    return keyboard_pop(&g_keyboard,event);
}
static int api_keyboard_get_state(u8* held,usize size,u32* modifiers) {
    if (g_keyboard_owner != g_current_pid || !held || size<SD_KEY_COUNT) return -1;
    keyboard_drain();
    for (unsigned i=0;i<SD_KEY_COUNT;i++)held[i]=g_keyboard.held[i];
    if (modifiers) *modifiers=keyboard_modifiers(&g_keyboard);
    return 0;
}
static u32 uptime_ms(void) {return task_millis();}
static const struct KernelApi g_kernel_api = {
    kernel_api_print_impl,
    kernel_api_clear_impl,
    kernel_api_put_char_impl,
    api_read_char_impl,
    kernel_api_read_char_nonblock,
    api_set_color,
    api_get_color,
    api_shutdown,
    api_reboot,
    api_suspend,
    api_hibernate,
    kernel_api_fs_read_file,
    kernel_api_fs_write_file,
    kernel_api_fs_append_file,
    kernel_api_fs_delete_file,
    kernel_api_fs_mkdir,
    kernel_api_fs_rmdir,
    kernel_api_fs_rename,
    kernel_api_fs_is_dir,
    kernel_api_fs_is_file,
    kernel_api_fs_get_mount_count,
    kernel_api_fs_get_mount_info,
    kernel_api_fs_list_dir,
    kernel_api_run_bin,
    kernel_api_run_bin_with_args,
    kernel_api_get_command_line,
    kernel_api_proc_spawn,
    kernel_api_proc_kill,
    kernel_api_proc_list,
    kernel_api_proc_getpid,
    kernel_api_lib_open,
    kernel_api_lib_get_export,
    kernel_api_lib_close,
    kernel_api_rtc_get_time,
    kernel_api_rtc_set_time,
    kernel_api_net_get_info,
    kernel_api_net_send_test,
    kernel_api_net_poll,
    kernel_api_net_resolve_host,
    kernel_api_net_ping_host,
    kernel_api_net_get_debug,
    api_video_mode,
    api_video_mode_ex,
    kernel_api_video_get_info,
    kernel_api_video_clear,
    kernel_api_video_put_pixel,
    kernel_api_video_fill_rect,
    kernel_api_video_draw_text,
    kernel_api_video_set_palette_rgb,
    kernel_api_video_blit_320x200,
    kernel_api_mouse_get_state,
    kernel_api_mouse_set_bounds,
    kernel_api_gpu_refresh,
    kernel_api_gpu_get_count,
    kernel_api_gpu_get_info,
    kernel_api_gpu_set_active,
    kernel_api_net_http_get,
    kernel_api_term_exec_capture,
    kernel_api_net_tcp_connect,
    kernel_api_net_tcp_send,
    kernel_api_net_tcp_recv,
    kernel_api_net_tcp_close,
    kernel_api_mem_alloc,
    kernel_api_mem_realloc,
    kernel_api_mem_free,
    kernel_api_video_blit_rect,
    kernel_api_video_blit_frame,
    kernel_api_display_refresh,
    kernel_api_display_get_count,
    kernel_api_display_get_info,
    kernel_api_display_set_active,
    kernel_api_audio_refresh,
    kernel_api_audio_get_count,
    kernel_api_audio_get_info,
    kernel_api_audio_set_active,
    kernel_api_audio_open,
    kernel_api_audio_write,
    kernel_api_audio_stop,
    kernel_api_fs_get_file_size,
    kernel_api_fs_read_area,
    kernel_api_font_get_data,
    kernel_api_font_set_data,
    kernel_api_audio_poll,
    kernel_api_audio_buffered_frames,
    kernel_api_audio_drain,
    kernel_api_audio_writable_frames,
    net_wifi_control,
    api_keyboard_capture,
    api_keyboard_read_event,
    api_keyboard_get_state,
    kernel_api_yield,
    api_desktop_start,
    api_window_surface,
    desktop_region,
    kernel_api_window_present,
    kernel_api_console_attach,
    desktop_console_read,
    textdisp_get_info,
    textdisp_set_active,
    uptime_ms,
    kernel_api_system_usage,
    kernel_api_proc_usage,
    monitor_control,
    desktop_control,
    users_control,
    volume_symlink,
    volume_readlink,
    net_transport,
    storage_control,
    usb_api_control,
    kernel_api_thread_create,
    kernel_api_thread_join,
    kernel_api_cwd_get,
    kernel_api_cwd_set,
    api_pty_control,
    api_semireboot,
    api_thread_set_tls,
    driver_control,
    api_thread_set_fault_handler,
    kernel_api_mem_protect,
    api_thread_wait,
    api_thread_wake,
    api_fs_write_area,
    api_thread_set_syscall_handler,
    api_mem_reserve,
    api_mem_release,
    api_mem_alias,
    kernel_api_mem_give,
    api_mem_present,
    api_fs_lazy_writes,
    api_mem_window,
    api_env_control,
    ipc_control
};
#include "api_gates.h"
#include "shutdown_screen.h"

static int video_set_mode_physical(int mode, int width, int height);
/* Returns if the computer has no usable ACPI; the caller then asks for the power
   button. Not used when startup failed: its messages must stay readable. */
static void power_off(void) {
    static struct KernelApi quiet;static char why[96];
    (void)api_fs_lazy_writes(0);
    int handle=kernel_api_lib_open("/SDOS/LIBS/BATTERY.LIB");
    int (*off)(const struct KernelApi*,char*,usize)=handle>0?kernel_api_lib_get_export(handle,"acpi_power_off"):0;
    if(!off)return;
    terminal_print("Switching off...\n");
    task_kernel_enter();                                   /* no other task writes from here on */
    (void)api_fs_lazy_writes(0);
    for(usize i=0;i<disk_get_count();i++)(void)disk_flush(disk_get_id(i));
    driver_shutdown_all();
    quiet=g_user_api;quiet.yield=0;
    (void)off(&quiet,why,sizeof(why));
    __asm__ volatile("sti");
    terminal_print("ACPI: ");terminal_print(why);terminal_print("\n");
}

static void shutdown_graphics_status(void) {
    if (g_video_mode != VIDEO_MODE_GFX_320X200X256) return;
    if (!g_gui_font_valid) derive_gui_font_from_text();
    kernel_api_video_set_palette_rgb(0, 16, 24, 32);
    kernel_api_video_set_palette_rgb(15, 255, 255, 255);
    if (!desktop_shutdown_ready(g_gui_font))
        shutdown_screen_draw(video_framebuffer_base(), g_video_width,
                             g_video_height, 0, 0, g_video_width,
                             g_video_height, g_gui_font);
    /* Accelerated blits may only update the shadow buffer. Present it before
       cli/hlt, when neither the compositor nor a later frame can flush it. */
    video_flush_planar(0, 0, g_video_width, g_video_height);
}

void kernel_api_power_shutdown(void) {
    /* Never resume another task that could repaint the final shutdown frame. */
    task_kernel_enter();
    (void)api_fs_lazy_writes(0);
    terminal_print("Stopping system activity...\n");
    terminal_print("DEVICE IS READY TO SHUTDOWN.\n");
    terminal_print("HOLD POWER BUTTON TO POWER OFF.\n");
    shutdown_graphics_status();
    halt_forever();
}

void kernel_api_power_reboot(void) {
    terminal_print("Rebooting...\n");
    __asm__ volatile ("cli");
    /* 1. Keyboard-controller reset pulse (bounded wait: a wedged or absent
          8042 must not hang the reboot). */
    for (u32 i = 0; i < 100000U && (inb(0x64) & 0x02); i++) {
    }
    outb(0x64, 0xFE);
    for (volatile u32 i = 0; i < 50000000U; i++) {
    }
    /* 2. PCI reset control register (Intel/AMD chipsets): full reset. */
    outb(0xCF9, 0x02);
    for (volatile u32 i = 0; i < 1000U; i++) {
    }
    outb(0xCF9, 0x0E);
    for (volatile u32 i = 0; i < 50000000U; i++) {
    }
    /* 3. Triple fault: load an empty IDT and raise an exception. */
    {
        static const struct __attribute__((packed)) { u16 limit; usize base; } empty = {0, 0};
        __asm__ volatile ("lidt %0; int3" : : "m"(empty));
    }
    halt_forever();
}

int kernel_api_power_semireboot(u32 flags) {
    if (flags & ~SEMIREBOOT_ANY_BUILD) return -1;
    if (soft_restart_prepare((flags & SEMIREBOOT_ANY_BUILD) != 0, kernel_api_print_impl)) return -1;
    kernel_api_print_impl("SEMIREBOOT: clearing memory and starting again...\n");
    /* Never resume another task: from here on it could only write to disks. */
    task_kernel_enter();
#ifdef SDOS_X86_64
    cpus_park();
#endif
    if (display_restore_boot_mode()) {
        task_kernel_leave();
        kernel_api_print_impl("SEMIREBOOT: the display did not return to its start mode. Use POWER REBOOT.\n");
        return -1;
    }
    (void)video_set_mode_physical(VIDEO_MODE_TEXT, 0, 0);
#ifdef SDOS_VIEWS
    paging_view_show(0);
#endif
#ifdef SDOS_X86_64
    paging_window(0);
#endif
    soft_restart_run();
}

void kernel_api_power_suspend(void) {
    acpi_probe_once();
    terminal_print("Suspending system...\n");
    if (g_acpi_present) {
        if (g_acpi_s3_supported) {
            terminal_print("ACPI S3 detected (stage 1). Using safe suspend fallback.\n");
        } else {
            terminal_print("ACPI present but S3 not detected. Using safe suspend fallback.\n");
        }
    } else {
        terminal_print("ACPI not detected. Using safe suspend fallback.\n");
    }
    terminal_print("Press any key to resume.\n");

    reset_keyboard_parser_state();

    for (;;) {
        if (poll_input_once() != 0) {
            break;
        }
        /* Sleep until the next interrupt, at the latest the timer's. */
        __asm__ volatile ("sti; hlt");
    }

    terminal_print("System resumed.\n");
}

static void hibernation_graphics_status(int complete) {
    if (g_video_mode != VIDEO_MODE_GFX_320X200X256) return;
    kernel_api_video_clear(17U);
    kernel_api_video_draw_text(16, 18, 231U,
                               complete ? "Hibernation complete!" : "Hibernating...");
    if (complete) {
        kernel_api_video_draw_text(16, 38, 250U,
                                   "Please hold power button to power off system.");
        kernel_api_video_draw_text(16, 58, 250U, "Hibernation will be waiting.");
        kernel_api_video_draw_text(16, 78, 250U,
                                   "The snapshot will restore automatically.");
    } else {
        kernel_api_video_draw_text(16, 38, 250U, "This may take some time.");
    }
}

void kernel_api_power_hibernate(void) {
#ifdef SDOS_X86_64
    terminal_print("Hibernation snapshots are not portable to x86_64 yet.\n");
#else
    const usize process_bytes = (HIBER_APP_CONTEXT_COUNT-1U)*sizeof(struct KernelProcess);
    for(int id=HIBER_APP_CONTEXT_COUNT;id<task_capacity();id++)if(task_live(id)){
        terminal_print("Hibernation cannot snapshot extended process slots yet. No snapshot written.\n");return;
    }
    const usize snapshot_size = sizeof(struct HiberSnapshotHeader) + process_bytes +
                                sizeof(g_current_cmdline) + HIBER_APP_MEMORY_SIZE +
                                HIBER_FRAMEBUFFER_SIZE * 2U + HIBER_TEXT_SIZE;
    struct HiberSnapshotHeader* header;
    u8* snapshot;
    u8* payload;
    u8* at;

    terminal_print("Hibernating... This may take some time.\n");
    snapshot = (u8*)kernel_api_mem_alloc(snapshot_size);
    if (!snapshot) {
        terminal_print("Hibernation failed: not enough contiguous kernel memory.\n");
        return;
    }
    header = (struct HiberSnapshotHeader*)snapshot;
    memory_clear(header, sizeof(*header));
    payload = snapshot + sizeof(*header);
    at = payload;
    memory_clear(at,process_bytes);
    for(int i=0;i<(int)HIBER_APP_CONTEXT_COUNT-1;i++) {
        struct KernelProcess* p=process_at(i);
        if(p)memory_copy(at+(usize)i*sizeof(*p),p,sizeof(*p));
    }
    at += process_bytes;
    memory_copy(at, g_current_cmdline, sizeof(g_current_cmdline));
    at += sizeof(g_current_cmdline);
    memory_copy(at, (const void*)(usize)g_app_memory_base,
                HIBER_APP_MEMORY_SIZE);
    at += HIBER_APP_MEMORY_SIZE;
    memory_copy(at, (const void*)(usize)HIBER_FRAMEBUFFER_ADDRESS,
                HIBER_FRAMEBUFFER_SIZE);
    at += HIBER_FRAMEBUFFER_SIZE;
    memory_copy(at, (const void*)(usize)HIBER_FRAMEBUFFER_NEW_ADDRESS,
                HIBER_FRAMEBUFFER_SIZE);
    at += HIBER_FRAMEBUFFER_SIZE;
    memory_copy(at, (const void*)(usize)HIBER_TEXT_ADDRESS, HIBER_TEXT_SIZE);
    hibernation_graphics_status(0);
    header->magic = HIBER_MAGIC;
    header->version = HIBER_VERSION;
    header->header_size = sizeof(*header);
    header->snapshot_size = (u32)snapshot_size;
    header->process_bytes = (u32)process_bytes;
    header->command_line_bytes = sizeof(g_current_cmdline);
    header->app_memory_bytes = HIBER_APP_MEMORY_SIZE;
    header->framebuffer_bytes = HIBER_FRAMEBUFFER_SIZE;
    header->text_bytes = HIBER_TEXT_SIZE;
    header->video_mode = (u32)g_video_mode;
    header->video_backend = (u32)g_video_backend;
    header->video_width = (u32)g_video_width;
    header->video_height = (u32)g_video_height;
    header->current_pid = (u32)g_current_pid;
    header->next_pid = (u32)g_next_pid;
    header->page_context = (u32)paging_get_current_context();
    header->app_memory_base = g_app_memory_base;
    __asm__ volatile (
        "movl %%eax, 0(%0)\n\t"
        "movl %%ebx, 4(%0)\n\t"
        "movl %%ecx, 8(%0)\n\t"
        "movl %%edx, 12(%0)\n\t"
        "movl %%esi, 16(%0)\n\t"
        "movl %%edi, 20(%0)\n\t"
        "movl %%ebp, 24(%0)\n\t"
        "movl %%esp, 28(%0)\n\t"
        "call 1f\n\t"
        "1: popl 32(%0)\n\t"
        "pushfl\n\t"
        "popl 36(%0)\n\t"
        "movw %%cs, 40(%0)\n\t"
        "movl %%cr3, %%eax\n\t"
        "movl %%eax, 44(%0)\n\t"
        : : "r"(&header->cpu_eax) : "eax", "memory");
    header->checksum = checksum_bytes(payload, snapshot_size - sizeof(*header));

    if (fat32_write_file(HIBER_SNAPSHOT_PATH, snapshot, snapshot_size) != 0) {
        kernel_api_mem_free(snapshot);
        terminal_print("Hibernation failed: the memory image could not be written.\n");
        return;
    }
    kernel_api_mem_free(snapshot);
    terminal_print("Hibernation complete! Please hold power button to power off system.\n");
    terminal_print("Hibernation will be waiting.\n");
    terminal_print("The snapshot will restore automatically on the next boot.\n");
    hibernation_graphics_status(1);
    halt_forever();
#endif
}

static usize hibernation_file_size(void) {
    struct FsDirEntry entry;
    usize index;
    for (index = 0U; fat32_list_dir("/SDOS", index, &entry) != 0; index++) {
        if (!entry.is_directory && strings_equal_ci(entry.name, "HIBER.BIN")) {
            return entry.size;
        }
    }
    return 0U;
}

int kernel_api_hibernation_restore(void) {
    const usize process_bytes = (HIBER_APP_CONTEXT_COUNT-1U)*sizeof(struct KernelProcess);
    const usize expected_size = sizeof(struct HiberSnapshotHeader) + process_bytes +
                                sizeof(g_current_cmdline) + HIBER_APP_MEMORY_SIZE +
                                HIBER_FRAMEBUFFER_SIZE * 2U + HIBER_TEXT_SIZE;
    usize file_size = hibernation_file_size();
    usize read_size = 0U;
    struct HiberSnapshotHeader* header;
    u8* snapshot;
    const u8* at;
    u32 clear = 0U;
    if (file_size != expected_size) return 0;
    snapshot = (u8*)kernel_api_mem_alloc(file_size);
    if (!snapshot) return -1;
    if (fat32_read_file(HIBER_SNAPSHOT_PATH, snapshot, file_size, &read_size) != 0 ||
        read_size != file_size) {
        kernel_api_mem_free(snapshot);
        return -1;
    }
    header = (struct HiberSnapshotHeader*)snapshot;
    if (header->magic != HIBER_MAGIC || header->version != HIBER_VERSION ||
        header->header_size != sizeof(*header) || header->snapshot_size != file_size ||
        header->process_bytes != process_bytes ||
        header->command_line_bytes != sizeof(g_current_cmdline) ||
        header->app_memory_bytes != HIBER_APP_MEMORY_SIZE ||
        header->framebuffer_bytes != HIBER_FRAMEBUFFER_SIZE ||
        header->text_bytes != HIBER_TEXT_SIZE ||
        checksum_bytes(snapshot + sizeof(*header), file_size - sizeof(*header)) !=
        header->checksum) {
        kernel_api_mem_free(snapshot);
        return -1;
    }
    if (header->app_memory_base != g_app_memory_base) {
        /* Firmware placed the app slots elsewhere this boot; never copy the
           image over memory that may now belong to the heap or firmware. */
        (void)fat32_write_file(HIBER_SNAPSHOT_PATH, &clear, sizeof(clear));
        kernel_api_mem_free(snapshot);
        terminal_print("Hibernation image discarded: application memory moved since it was saved.\n");
        return 0;
    }
    terminal_print("Hibernation image found. Restoring managed memory...\n");
    at = snapshot + sizeof(*header) + process_bytes + sizeof(g_current_cmdline);
    memory_copy((void*)(usize)g_app_memory_base, at, HIBER_APP_MEMORY_SIZE);
    at += HIBER_APP_MEMORY_SIZE;
    /* A framebuffer is only interactive together with the exact suspended
       process CPU context. Keep the newly initialized display instead of
       restoring an inert last frame over the fresh startup application. */
    at += HIBER_FRAMEBUFFER_SIZE * 2U + HIBER_TEXT_SIZE;
    (void)fat32_write_file(HIBER_SNAPSHOT_PATH, &clear, sizeof(clear));
    kernel_api_mem_free(snapshot);
    terminal_print("Hibernation restore complete. Starting a fresh application session.\n");
    return 1;
}

static void clamp_requested_resolution(int* width, int* height) {
    if (*width < VIDEO_MIN_WIDTH) {
        *width = VIDEO_MIN_WIDTH;
    }
    if (*height < VIDEO_MIN_HEIGHT) {
        *height = VIDEO_MIN_HEIGHT;
    }
    if (*width > VIDEO_MAX_WIDTH) {
        *width = VIDEO_MAX_WIDTH;
    }
    if (*height > VIDEO_MAX_HEIGHT) {
        *height = VIDEO_MAX_HEIGHT;
    }

    *width &= ~7;
    *height &= ~1;
    if (*width < VIDEO_MIN_WIDTH) {
        *width = VIDEO_MIN_WIDTH;
    }
    if (*height < VIDEO_MIN_HEIGHT) {
        *height = VIDEO_MIN_HEIGHT;
    }
}

static int video_set_mode_physical(int mode, int width, int height) {
    int target_w;
    int target_h;

    if (!g_display_initialized) {
        kernel_api_display_refresh();
    }

    if (g_display_driver_count == 0) {
        return -1;
    }

    display_sync_active_backend();

    if (mode == VIDEO_MODE_GFX_320X200X256) {
        target_w = (width > 0) ? width : VGA_GFX_WIDTH;
        target_h = (height > 0) ? height : VGA_GFX_HEIGHT;
        if(!video_uses_surface())clamp_requested_resolution(&target_w, &target_h);

        if (g_video_mode == VIDEO_MODE_TEXT) {
            vga_save_text_font_once();
        }

        if(video_uses_surface()) {
            return display_surface_mode(width,height);
        }

        if (g_video_backend == VIDEO_BACKEND_BGA) {
            if (bga_set_mode_8(target_w, target_h)) {
                vga_load_xterm_palette();
                g_video_mode = VIDEO_MODE_GFX_320X200X256;
                g_video_width = target_w;
                g_video_height = target_h;
                mouse_driver_set_bounds(g_video_width - 1, g_video_height - 1);
                (void)mouse_driver_init();
                return 0;
            }
            if (target_w != VGA_GFX_WIDTH || target_h != VGA_GFX_HEIGHT) {
                return -1;
            }
            display_force_vga_active();
        }

        if (target_w != VGA_GFX_WIDTH || target_h != VGA_GFX_HEIGHT) {
            return -1;
        }
        g_bga_lfb_addr = 0;
        vga_write_regs(g_vga_mode13_regs);
        vga_load_xterm_palette();
        g_video_mode = VIDEO_MODE_GFX_320X200X256;
        g_video_width = VGA_GFX_WIDTH;
        g_video_height = VGA_GFX_HEIGHT;
        mouse_driver_set_bounds(g_video_width - 1, g_video_height - 1);
        (void)mouse_driver_init();
        return 0;
    }

    if (mode == VIDEO_MODE_TEXT) {
        if(boot_video_valid()) {
            boot_video()->text_mode=1;
            g_video_mode=VIDEO_MODE_TEXT;g_video_width=80;g_video_height=25;
            vga_restore_text_font();terminal_set_color(0x07);terminal_clear();
            mouse_driver_set_bounds(79,24);return 0;
        }
        if (g_video_backend == VIDEO_BACKEND_BGA) {
            bga_write_reg(BGA_INDEX_ENABLE, BGA_DISABLED);
        }
        g_bga_lfb_addr = 0;
        vga_write_regs(g_vga_mode3_regs);
        vga_restore_text_font();
        g_video_mode = VIDEO_MODE_TEXT;
        g_video_width = 80;
        g_video_height = 25;
        mouse_driver_set_bounds(79, 24);
        terminal_set_color(0x07);
        terminal_clear();
        return 0;
    }

    return -1;
}

int desktop_physical_mode(int width,int height) {
    return video_set_mode_physical(VIDEO_MODE_GFX_320X200X256,width,height);
}
int kernel_api_video_set_mode_ex(int mode,int width,int height) {
    /* Only the WM's validated monitor transaction can modeset a live desktop. */
    if(desktop_active())return mode==VIDEO_MODE_TEXT?desktop_start(DESKTOP_REQUEST_TEXT):0;
    return video_set_mode_physical(mode,width,height);
}
int kernel_api_video_set_mode(int mode) {
    if (mode == VIDEO_MODE_GFX_320X200X256) {
        return kernel_api_video_set_mode_ex(mode, 0, 0);
    }
    return kernel_api_video_set_mode_ex(mode, 0, 0);
}

int desktop_physical_info(struct VideoInfo* out_info) {
    if (!out_info) {
        return -1;
    }

    out_info->mode = g_video_mode;
    out_info->width = g_video_width;
    out_info->height = g_video_height;
    out_info->bpp = (g_video_mode == VIDEO_MODE_GFX_320X200X256) ? 8 : 0;
    out_info->backend = g_video_backend;
    return 0;
}

int kernel_api_video_get_info(struct VideoInfo* out_info) {
    int result=desktop_physical_info(out_info);
    if(!result)desktop_dimensions(&out_info->width,&out_info->height);
    return result;
}

void kernel_api_video_clear(u8 color) {
    u32 i;
    volatile u8* fb;
    struct KernelGpuDriver* driver;

    if (g_video_mode != VIDEO_MODE_GFX_320X200X256) {
        return;
    }

    fb = video_framebuffer_base();
    driver = gpu_active_driver();
    if (driver && driver->fill_rect) {
        driver->fill_rect(fb, g_video_width, 0, 0,
                          g_video_width, g_video_height, color);
        return;
    }
    for (i = 0; i < video_pixel_count(); i++) {
        fb[i] = color;
    }
    video_flush_planar(0,0,g_video_width,g_video_height);
}

void kernel_api_video_put_pixel(int x, int y, u8 color) {
    if (g_video_mode != VIDEO_MODE_GFX_320X200X256) {
        return;
    }
    video_put_pixel_clipped(x, y, color);
    video_flush_planar(x,y,1,1);
}

void kernel_api_video_fill_rect(int x, int y, int w, int h, u8 color) {
    int px;
    int py;
    int sx = x;
    int sy = y;
    int ex = x + w;
    int ey = y + h;
    volatile u8* fb;
    struct KernelGpuDriver* driver;

    if (g_video_mode != VIDEO_MODE_GFX_320X200X256 || w <= 0 || h <= 0) {
        return;
    }

    if (sx < 0) {
        sx = 0;
    }
    if (sy < 0) {
        sy = 0;
    }
    if (ex > g_video_width) {
        ex = g_video_width;
    }
    if (ey > g_video_height) {
        ey = g_video_height;
    }

    if (sx >= ex || sy >= ey) {
        return;
    }

    fb = video_framebuffer_base();
    driver = gpu_active_driver();
    if (driver && driver->fill_rect) {
        driver->fill_rect(fb, g_video_width, sx, sy,
                          ex - sx, ey - sy, color);
        return;
    }
    for (py = sy; py < ey; py++) {
        for (px = sx; px < ex; px++) {
            fb[(u32)py * (u32)g_video_width + (u32)px] = color;
        }
    }
    video_flush_planar(sx,sy,ex-sx,ey-sy);
}

void kernel_api_video_draw_text(int x, int y, u8 color, const char* text) {
    int cx = x;
    int first_y=y;

    if (g_video_mode != VIDEO_MODE_GFX_320X200X256 || !text) {
        return;
    }

    while (*text) {
        char c = *text++;
        if (c == '\n') {
            cx = x;
            y += 10;
            continue;
        }
        video_draw_char_8x8(cx, y, color, c);
        cx += 8;
        if (cx + 7 >= g_video_width) {
            cx = x;
            y += 10;
        }
    }
    video_flush_planar(0,first_y,g_video_width,y-first_y+8);
}

void kernel_api_video_set_palette_rgb(u8 index, u8 r, u8 g, u8 b) {
    if (g_video_mode != VIDEO_MODE_GFX_320X200X256) {
        return;
    }
    monitors_palette(index,r,g,b);
    if(video_uses_surface() && g_planar_palette) {
        g_planar_palette(index,r,g,b);video_flush_planar(0,0,g_video_width,g_video_height);
    } else vga_set_palette_rgb(index, r, g, b);
}

void kernel_api_video_blit_320x200(const u8* frame_buffer) {
    volatile u8* fb;
    u32 x;
    u32 y;

    if (g_video_mode != VIDEO_MODE_GFX_320X200X256 || !frame_buffer) {
        return;
    }

    fb = video_framebuffer_base();
    if (g_video_width == VGA_GFX_WIDTH && g_video_height == VGA_GFX_HEIGHT) {
        u32 i;
        for (i = 0; i < (u32)VGA_GFX_WIDTH * (u32)VGA_GFX_HEIGHT; i++) {
            fb[i] = frame_buffer[i];
        }
        return;
    }

    for (y = 0; y < (u32)g_video_height; y++) {
        u32 src_y = (y * (u32)VGA_GFX_HEIGHT) / (u32)g_video_height;
        for (x = 0; x < (u32)g_video_width; x++) {
            u32 src_x = (x * (u32)VGA_GFX_WIDTH) / (u32)g_video_width;
            fb[y * (u32)g_video_width + x] = frame_buffer[src_y * (u32)VGA_GFX_WIDTH + src_x];
        }
    }
    video_flush_planar(0,0,g_video_width,g_video_height);
}

void kernel_api_video_blit_rect(const u8* frame_buffer, int source_stride,
                                int x, int y, int w, int h) {
    volatile u8* destination;
    int sx = x;
    int sy = y;
    int ex = x + w;
    int ey = y + h;
    int py;
    struct KernelGpuDriver* driver;

    if (g_video_mode != VIDEO_MODE_GFX_320X200X256 || !frame_buffer ||
        source_stride <= 0 || w <= 0 || h <= 0) {
        return;
    }
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;
    if (ex > g_video_width) ex = g_video_width;
    if (ex > source_stride) ex = source_stride;
    if (ey > g_video_height) ey = g_video_height;
    if (sx >= ex || sy >= ey) return;

    destination = video_framebuffer_base();
    driver = gpu_active_driver();
    if (driver && driver->blit_rect) {
        driver->blit_rect(destination, g_video_width,
                          frame_buffer, source_stride,
                          sx, sy, ex - sx, ey - sy);
        return;
    }
    for (py = sy; py < ey; py++) {
        const u8* source_row = frame_buffer +
            (usize)py * (usize)source_stride + (usize)sx;
        volatile u8* destination_row = destination +
            (usize)py * (usize)g_video_width + (usize)sx;
        int px;
        for (px = sx; px < ex; px++) {
            *destination_row++ = *source_row++;
        }
    }
    video_flush_planar(sx,sy,ex-sx,ey-sy);
}

/* Remote debugging screenshots of programs using the video API (EZBOOT's
   graphical setup, full-screen apps): the 8-bit linear framebuffer. */
int kernel_api_video_snapshot(const u8** pixels,int* stride,int* width,int* height) {
    if(g_video_mode!=VIDEO_MODE_GFX_320X200X256||g_video_width<=0||g_video_height<=0)return -1;
    *pixels=(const u8*)video_framebuffer_base();*stride=g_video_width;
    *width=g_video_width;*height=g_video_height;return *pixels?0:-1;
}
void kernel_api_video_blit_frame(const u8* frame_buffer, int source_stride) {
    kernel_api_video_blit_rect(frame_buffer, source_stride, 0, 0,
                               g_video_width, g_video_height);
}

int desktop_raw_mouse(struct MouseState* out_state) {
    usize guard = 0;
    u8 status;
    u8 data;
    int input_kind;

    if (!out_state) {
        return -1;
    }

    if (mouse_driver_init() != 0) {
        return -1;
    }

    struct RemoteMouse remote;
    if(remote_dbg_take_mouse&&remote_dbg_take_mouse(&remote)) {
        /* One at a time: a click must be seen before its release. */
        if(remote.absolute)mouse_driver_usb_event(-32767,-32767,remote.buttons);
        mouse_driver_usb_event(remote.x,remote.y,remote.buttons);
        return mouse_driver_get_state(out_state);
    }

    while (guard < PS2_INPUT_DRAIN_LIMIT) {
        input_kind = mouse_driver_read_input(&status, &data);
        if (input_kind == MOUSE_INPUT_NONE) {
            break;
        }
        if (input_kind == MOUSE_INPUT_KEYBOARD && (status & 0xC0U) == 0U) {
            char key = decode_keyboard_scancode(data);
            if(desktop_active())desktop_input_key(key);
            else if (key != 0 && g_pending_key == 0) {
                g_pending_key = key;
            }
        }
        guard++;
    }

    return mouse_driver_get_state(out_state);
}

int kernel_api_mouse_get_state(struct MouseState* out_state) {
    return desktop_active()?desktop_mouse(out_state):desktop_raw_mouse(out_state);
}

void desktop_raw_blit(const u8* pixels,int stride,int x,int y,int w,int h) {
    kernel_api_video_blit_rect(pixels,stride,x,y,w,h);
}

int desktop_raw_deep(void){return g_planar_present32&&video_uses_surface()&&g_planar_shadow?1:0;}
/* deep: exact colours beside the palette indices, see framebuffer_driver.h. */
void desktop_raw_blit32(const u8* pixels,const u32* deep,int stride,int x,int y,int w,int h) {
    if(!deep||!g_planar_present32||!video_uses_surface()||!g_planar_shadow||!pixels||
       g_video_mode!=VIDEO_MODE_GFX_320X200X256||stride<g_video_width) {
        kernel_api_video_blit_rect(pixels,stride,x,y,w,h);return;
    }
    int right=x+w,bottom=y+h;
    if(x<0)x=0;
    if(y<0)y=0;
    if(right>g_video_width)right=g_video_width;
    if(bottom>g_video_height)bottom=g_video_height;
    if(x>=right||y>=bottom)return;
    for(int row=y;row<bottom;row++)
        memory_copy(g_planar_shadow+(usize)row*(usize)g_video_width+x,pixels+(usize)row*(usize)stride+x,(usize)(right-x));
    g_planar_present32(pixels,deep,stride,x,y,right-x,bottom-y);
}

void kernel_api_mouse_set_bounds(int max_x, int max_y) {
    if(desktop_active())return;
    mouse_driver_set_bounds(max_x, max_y);
}
void desktop_raw_mouse_bounds(int max_x,int max_y) {
    mouse_driver_set_bounds(max_x,max_y);
}

int kernel_api_fs_read_file(const char* path, void* data, usize max_size, usize* out_size) {
    u8* bytes = (u8*)data;
    usize i;

    if (path && (strings_equal(path, "/dev/zero") || strings_equal(path, "/dev/urandom"))) {
        if (max_size > 0U && !data) {
            return -1;
        }
        if (!strings_equal(path, "/dev/zero")) random_bytes(bytes, max_size);
        else for (i = 0; i < max_size; i++) bytes[i] = 0;
        if (out_size) {
            *out_size = max_size;
        }
        return 0;
    }

    return fat32_read_file(path, data, max_size, out_size);
}

int kernel_api_fs_read_area(const char* path, usize offset, void* data,
                            usize length, usize* out_read) {
    u8* bytes = (u8*)data;
    usize i;

    if (path && (strings_equal(path, "/dev/zero") ||
                 strings_equal(path, "/dev/urandom"))) {
        (void)offset;
        if (length > 0U && !data) return -1;
        if (!strings_equal(path, "/dev/zero")) random_bytes(bytes, length);
        else for (i = 0U; i < length; i++) bytes[i] = 0U;
        if (out_read) *out_read = length;
        return 0;
    }
    return fat32_read_area(path, offset, data, length, out_read);
}

int kernel_api_fs_write_file(const char* path, const void* data, usize size) {
    if (path && (strings_equal(path, "/dev/zero") || strings_equal(path, "/dev/urandom"))) {
        return -1;
    }
    return fat32_write_file(path, data, size);
}

int kernel_api_fs_append_file(const char* path, const void* data, usize size) {
    if (path && (strings_equal(path, "/dev/zero") || strings_equal(path, "/dev/urandom"))) {
        return -1;
    }
    return fat32_append_file(path, data, size);
}

int kernel_api_fs_delete_file(const char* path) {
    return fat32_delete_file(path);
}

int kernel_api_fs_mkdir(const char* path) {
    return fat32_mkdir(path);
}

int kernel_api_fs_rmdir(const char* path) {
    return fat32_rmdir(path);
}

int kernel_api_fs_rename(const char* old_path, const char* new_path) {
    return fat32_rename(old_path, new_path);
}

int kernel_api_fs_is_dir(const char* path) {
    return fat32_is_dir(path);
}

int kernel_api_fs_is_file(const char* path) {
    if (path && (strings_equal(path, "/dev/zero") || strings_equal(path, "/dev/urandom"))) {
        return 1;
    }
    return fat32_is_file(path);
}

int kernel_api_fs_get_file_size(const char* path, usize* out_size) {
    if (path && (strings_equal(path, "/dev/zero") ||
                 strings_equal(path, "/dev/urandom"))) {
        return -1;
    }
    return fat32_get_file_size(path, out_size);
}

usize kernel_api_fs_get_mount_count(void) {
    return fat32_get_mount_count();
}

int kernel_api_fs_get_mount_info(usize index, struct FsMountInfo* out_info) {
    return fat32_get_mount_info(index, out_info);
}

int kernel_api_fs_list_dir(const char* path, usize index, struct FsDirEntry* out_entry) {
    return fat32_list_dir(path, index, out_entry);
}

static int launch_binary_internal(const char* path, const char* args, int reload_terminal_after_return, int pid_for_run) {
    user_entry_t entry;
    usize loaded_size = 0;
    void* load_address = 0;
    char previous_cmdline[CMDLINE_MAX];
    int previous_pid = g_current_pid;
    int previous_page_context = paging_get_current_context();
    int previous_video_mode = g_video_mode;
    int target_page_context = 0;
    int target_slot = -1;

    if (!path || path[0] == 0) {
        return -1;
    }

    if (pid_for_run > 0) {
        target_slot = find_process_slot_by_pid(pid_for_run);
        if (target_slot >= 0 && process_at(target_slot)->used) {
            target_page_context = process_at(target_slot)->page_context;
        }
    }

    if(!users_run_allowed(path,0)) {
        terminal_print("Not allowed to run ");terminal_print(path);terminal_print(".\n");
        return -1;
    }
    if(!paging_prepare_context(target_page_context))return -1;
    string_copy(previous_cmdline, g_current_cmdline, sizeof(previous_cmdline));
    string_copy(g_current_cmdline, args, sizeof(g_current_cmdline));
    g_current_pid = pid_for_run;
    paging_switch_context(target_page_context);

#ifdef SDOS_X86_64
    struct Image64 image={0};
    int load_error=image_load64(path,&image,0);
    if(load_error) {
        /* -1: size not readable, -2: memory, -3: read failed or not a valid program. */
        terminal_print("Cannot load ");terminal_print(path);
        terminal_print(load_error==-1?": cannot read its size.\n":load_error==-2?": not enough memory.\n":": read error or not a valid program.\n");
#else
    /* i686: a relocatable ELF app in its own heap allocation, sized to the
       image (no fixed slot, so no app size limit beyond free memory). */
    void* app_allocation=0;usize app_base=0,app_size=0;
    if(kernel_api_load_app_image_at(path,&app_allocation,&entry,&app_base,&app_size)) {
#endif
        (void)loaded_size;(void)load_address;
        string_copy(g_current_cmdline, previous_cmdline, sizeof(g_current_cmdline));
        g_current_pid = previous_pid;
        paging_switch_context(previous_page_context);
        return -1;
    }

#ifdef SDOS_X86_64
    entry=(user_entry_t)image.entry;
    if(target_slot>=0)process_at(target_slot)->image=image.allocation;
    int tagged=(image.flags&SDOS_ELF_RING_MASK)==SDOS_ELF_RING_MAGIC;
    int ring3=tagged&&(image.flags&SDOS_ELF_RING3);
    int bsod=tagged&&!ring3&&(image.flags&SDOS_ELF_BSOD);
#else
    if(target_slot>=0)process_at(target_slot)->image=app_allocation;
    /* The tagged entry stub (bin_entry_ring3/bsod.asm) marks the ring. */
    int ring3=ring3_flat_image((const void*)entry);
    int bsod=ring3_flat_image_bsod((const void*)entry);
#endif
    if(!ring3&&!users_run_allowed(path,1)) {
        terminal_print("Not allowed to run ");terminal_print(path);terminal_print(": it is ring 0 code.\n");
#ifdef SDOS_X86_64
        free64(image.allocation);
#else
        kernel_api_mem_free(app_allocation);
#endif
        if(target_slot>=0)process_at(target_slot)->image=0;
        string_copy(g_current_cmdline, previous_cmdline, sizeof(g_current_cmdline));
        g_current_pid = previous_pid;
        paging_switch_context(previous_page_context);
        return -1;
    }
    int first_thread=g_next_pid;
#ifdef SDOS_X86_64
    usize image_base=(usize)image.base,image_size=image.size;int relocatable=1;
#else
    usize image_base=app_base,image_size=app_size;int relocatable=1;
#endif
    if(target_slot>=0) {
        process_at(target_slot)->image_base=image_base;process_at(target_slot)->image_size=image_size;
        process_at(target_slot)->image_relocatable=relocatable;
        process_at(target_slot)->image_ring3=ring3;process_at(target_slot)->image_bsod=bsod;
    }
    int memory_view=1;
#ifdef SDOS_VIEWS
    if(ring3&&target_slot>=0&&g_user[0].count) {
        struct KernelProcess* p=process_at(target_slot);
        if(!p->view)p->view=paging_view_create(p->pid);
        memory_view=p->view!=0;
        paging_view_show(p->view);
    }
#endif
    task_app_enter();
    if(ring3) {
        /* SDOS_RING=3 apps run at CPL 3 and reach the kernel by syscall. */
        void* local_stack=0;
        struct Ring3Fault fault;
        int rc=!memory_view?-2:ring3_run(entry,target_slot>=0?&process_at(target_slot)->user_stack:&local_stack,&fault);
        task_app_leave();
        if(rc==-1||rc==-2){terminal_print("Cannot start ring 3 app: ");terminal_print(path);terminal_print("\n");}
        if(rc<=-100&&fault.vector!=0xffffffffU)crash_report(path,pid_for_run>0?pid_for_run:g_current_pid,0,&fault,image_base,image_size,relocatable,3);
    } else {
        /* Ring 0 apps: a fault in the app's own code stops only the app
           (SDOS_I_LOVE_BSODS=1 keeps the old halt-the-machine behaviour). */
        struct Ring3Fault fault;
        int rc=ring0_run((const void*)entry,(usize)&g_user_api,image_base,image_base+image_size,bsod,&fault);
        task_app_leave();
        if(rc<=-100&&fault.vector!=0xffffffffU)crash_report(path,pid_for_run>0?pid_for_run:g_current_pid,0,&fault,image_base,image_size,relocatable,0);
    }
    /* Threads this run created must not outlive its image and memory. */
    threads_stop(task_current(),first_thread);
#ifdef SDOS_X86_64
    free64(image.allocation);
#else
    kernel_api_mem_free(app_allocation);
#endif
    if(target_slot>=0)process_at(target_slot)->image=0;

    /* Restore text mode when a GUI app was launched directly from text mode. */
    if (!desktop_active() && previous_video_mode == VIDEO_MODE_TEXT && g_video_mode != VIDEO_MODE_TEXT) {
        (void)kernel_api_video_set_mode(VIDEO_MODE_TEXT);
    }

    /* The old "reload the terminal into the app slot" path is gone: apps no
       longer share one fixed address, and every caller passes 0. */
    (void)reload_terminal_after_return;

    string_copy(g_current_cmdline, previous_cmdline, sizeof(g_current_cmdline));
    g_current_pid = previous_pid;
    paging_switch_context(previous_page_context);
    return 0;
}

static void run_one_background_process(void) {
    kernel_api_yield();
}

void task_select(int id) {
    struct KernelProcess* p=id>0?process_at(id-1):0;   /* below 0: a processor without work */
    /* A thread runs as its owner: same pid (memory ownership) and memory. */
    int thread=p&&p->used&&p->thread_owner;
    g_current_pid=p?(thread?p->owner_pid:p->pid):0;
    paging_switch_context(thread?p->page_context:id<0?0:id);
#ifdef SDOS_VIEWS
    struct KernelProcess* owner=thread?process_at(p->page_context-1):p;
    paging_view_show(owner?owner->view:0);
#endif
#ifdef SDOS_X86_64
    paging_window(owner?owner->window:0);
#endif
    ring3_task_switched(id);
}

static void process_entry(void) {
    int id=task_current(),slot=id-1;
    struct KernelProcess* p=process_at(slot);
    p->state=PROC_STATE_RUNNING;
    int rc=launch_binary_internal(p->path,p->args,0,p->pid);
    if(g_keyboard_owner==p->pid)reset_keyboard_parser_state();
    desktop_release(id);
    task_set_data(id,TASK_DATA_CAPTURE,0);
    pty_release_owner(id);
    net_transport_release_owner(id);ipc_release_owner(id);
    usb_api_release_owner(id);
    kernel_api_lib_release_owner(id);
    kernel_api_mem_release_owner(p->pid);
    env_drop(p->env);p->env=0;
    /* Preserve the session/service ownership tree when a launcher exits.
       Otherwise its background children evade later session termination. */
    int parent=find_process_slot_by_pid(p->parent_pid)>=0?p->parent_pid:0;
    for(int i=0;i<PROCESS_CAPACITY;i++){
        struct KernelProcess* child=process_at(i);
        if(child&&child->used&&child->parent_pid==p->pid)child->parent_pid=parent;
    }
    p->exit_code=rc;p->state=PROC_STATE_EXITED;p->used=0;
    task_finish();
}

void kernel_api_yield(void) {
    if(!media_wait_mask()){
        net_background_poll();
        desktop_pump();
    }
    task_yield();
    if(!media_wait_mask())desktop_pump();
}
void kernel_api_window_present(const u8* pixels,int stride) {
    desktop_present(pixels,stride);
    kernel_api_yield();
}
int kernel_api_console_attach(int pid) {
    int slot=find_process_slot_by_pid(pid);
    return slot<0||!users_can_control(slot+1)?-1:desktop_console_attach(slot+1);
}

/* Application threads: one process slot each (own pid as thread id, own
   kernel stack and task), parented to the owner so kill/termination take
   them along. g_current_pid and the page context are the owner's. */
static void thread_task(void) {
    int id=task_current();
    struct KernelProcess* p=process_at(id-1);
    p->state=PROC_STATE_RUNNING;
    task_app_enter();
    if(p->thread_ring3) {
        struct Ring3Fault fault;
        int rc=ring3_run_arg((const void*)p->thread_entry,(usize)p->thread_arg,p->thread_stack,&p->user_stack,&fault);
        task_app_leave();   /* a crash report uses files and the heap */
        if(rc<=-100&&fault.vector!=0xffffffffU)
            crash_report(p->path,p->pid,1,&fault,p->image_base,p->image_size,p->image_relocatable,3);
    } else {
        struct Ring3Fault fault;
        int rc=ring0_run((const void*)p->thread_entry,(usize)p->thread_arg,p->image_base,p->image_base+p->image_size,p->image_bsod,&fault);
        task_app_leave();
        if(rc<=-100&&fault.vector!=0xffffffffU)
            crash_report(p->path,p->pid,1,&fault,p->image_base,p->image_size,p->image_relocatable,0);
    }
    task_set_data(id,TASK_DATA_CAPTURE,0);
    pty_release_owner(id);
    net_transport_release_owner(id);ipc_release_owner(id);
    usb_api_release_owner(id);
    kernel_api_lib_release_owner(id);
    desktop_release(id);
    p->exit_code=0;p->state=PROC_STATE_EXITED;p->used=0;
    task_finish();
}
int kernel_api_thread_create(void (*entry)(void*),void* arg,usize stack_size) {
    /* The owner is the process, also when one of its threads starts another:
       threads_stop() must find all of them when the process ends. */
    int owner=kernel_api_process_task(task_current());
    if(!entry||task_termination_requested(owner)||task_termination_requested(task_current())||g_next_pid<=0)return -1;
    if(!stack_size)stack_size=128U*1024U;
    if(stack_size<16384U||stack_size>8U*1024U*1024U)return -1;
    int ring3=ring3_task_active();
    int slot=alloc_process_slot();
    if(slot<0)return -1;
    struct KernelProcess* p=process_at(slot);
    /* Ring 3 code runs on its own user stack; ring 0 code on the task stack. */
    usize kernel_stack=ring3?64U*1024U:stack_size;
    void* usable=0;
    void* stack=guarded_stack_alloc(kernel_stack,&usable);
    if(!stack){p->used=0;return -1;}
    guarded_stack_free(p->stack);
    p->stack=stack;p->image=0;p->user_stack=0;
    p->pid=g_next_pid;p->parent_pid=g_current_pid;p->owner_pid=g_current_pid;
    p->thread_owner=owner;p->thread_ring3=ring3;p->thread_entry=entry;p->thread_arg=arg;
    p->thread_stack=stack_size;p->page_context=paging_get_current_context();
    p->state=PROC_STATE_READY;p->exit_code=0;p->is_background=1;
    struct KernelProcess* parent=owner?process_at(owner-1):0;
    string_copy(p->path,parent&&parent->used?parent->path:"kernel",sizeof(p->path));
    p->image_base=parent?parent->image_base:0;p->image_size=parent?parent->image_size:0;
    p->image_relocatable=parent?parent->image_relocatable:0;
    p->image_ring3=parent?parent->image_ring3:0;p->image_bsod=parent?parent->image_bsod:0;
    string_copy(p->args,"[thread]",sizeof(p->args));
    task_set_data(slot+1,TASK_DATA_CAPTURE,capture_at(owner));
    pty_inherit(slot+1,owner);
    /* Its output (and crash reports) go to the process' console window. */
    (void)desktop_share_console(slot+1,owner);
    if(task_create(slot+1,usable,kernel_stack,thread_task)) {
        task_set_data(slot+1,TASK_DATA_CAPTURE,0);pty_release_owner(slot+1);desktop_release(slot+1);
        guarded_stack_free(p->stack);p->stack=0;p->thread_owner=0;p->used=0;return -1;
    }
    g_next_pid=g_next_pid==0x7fffffff?0:g_next_pid+1;
    return p->pid;
}
int kernel_api_process_task(int task) {
    struct KernelProcess* p=task>0?process_at(task-1):0;
    return p&&p->used&&p->thread_owner?p->thread_owner:task;
}
/* ---- current directory ---------------------------------------------- */
static struct KernelProcess* current_process_record(void) {
    int owner=kernel_api_process_task(task_current());
    struct KernelProcess* p=owner>0?process_at(owner-1):0;
    return p&&p->used?p:0;
}
static const char* task_cwd(void) {
    struct KernelProcess* p=current_process_record();
    return p&&p->cwd[0]?p->cwd:0;
}
int kernel_api_cwd_get(char* out,usize size) {
    if(!out||!size)return -1;
    char home[SDOS_CWD_MAX];
    const char* cwd=task_cwd();
    if(!cwd){if(users_normalize_path("~",home,sizeof(home)))string_copy(home,"/",sizeof(home));cwd=home;}
    if(!string_fits(cwd,size))return -1;
    string_copy(out,cwd,size);
    return 0;
}
int kernel_api_cwd_set(const char* path) {
    struct KernelProcess* p=current_process_record();
    char full[SDOS_CWD_MAX];
    if(!p||!path||!*path||users_normalize_path(path,full,sizeof(full)))return -1;
    if(!fat32_is_dir(full))return fat32_is_file(full)?-2:-1;
    string_copy(p->cwd,full,sizeof(p->cwd));
    return 0;
}
#include "kernel_env.h"
int kernel_api_thread_join(int thread_id,u32 timeout_ms) {
    u32 start=uptime_ms();
    for(;;) {
        int slot=find_process_slot_by_pid(thread_id);
        if(slot<0)return 0;
        struct KernelProcess* p=process_at(slot);
        /* Only the owning process may wait for (and so observe) its threads. */
        if(!p->thread_owner||p->owner_pid!=g_current_pid)return -1;
        if(timeout_ms!=0xffffffffU&&(u32)(uptime_ms()-start)>=timeout_ms)return 1;
        if(task_termination_requested(task_current()))return 1;
        wait_round(1);
    }
}
static void threads_stop(int owner,int first_pid) {
    for(;;) {
        int live=0;
        for(int i=0;i<PROCESS_CAPACITY;i++) {
            struct KernelProcess* p=process_at(i);
            if(!p||!p->used||!p->thread_owner||p->thread_owner!=owner||p->pid<first_pid)continue;
            live++;task_request_terminate(i+1);
        }
        if(!live)return;
        kernel_api_yield();
    }
}

int kernel_api_proc_spawn(const char* path, const char* args, int background) {
    if(task_termination_requested(task_current())||!path||!*path||g_next_pid<=0)return -1;
    /* Relative and ~ paths name a file from the caller's current directory. */
    char full_path[PROC_PATH_MAX];
    if(path[0]!='/'){if(users_normalize_path(path,full_path,sizeof(full_path)))return -1;path=full_path;}
    const char* parent_cwd=task_cwd();
    /* A truncated path could name, and launch, a different file. */
    if(!string_fits(path,PROC_PATH_MAX)||(args&&!string_fits(args,PROC_ARGS_MAX)))return -1;
    int slot=alloc_process_slot();
    (void)background;
    if(slot<0)return -1;
    struct KernelProcess* p=process_at(slot);
    if(!paging_prepare_context(slot+1)){p->used=0;return -1;}
    void* usable=0;
    void* stack=guarded_stack_alloc(128U*1024U,&usable);
    if(!stack){p->used=0;return -1;}
    if(desktop_inherit(slot+1,task_current())){desktop_release(slot+1);guarded_stack_free(stack);p->used=0;return -1;}
    guarded_stack_free(p->stack);
    p->stack=stack;p->image=0;p->thread_owner=0;
    p->pid=g_next_pid;p->mem_group=0;
    int service=strings_equal(path,APPBOX_SERVICE)&&args&&strings_equal(args,APPBOX_DETACHED);
    int detached=service||strings_equal(path,"/SDOS/GUI/CORE/WM.BIN");
    if(service)desktop_release(slot+1);
    if(detached&&!service&&remote_refused("The desktop")){desktop_release(slot+1);guarded_stack_free(p->stack);p->stack=0;p->used=0;return -1;}
    p->parent_pid=detached?0:g_current_pid;
    p->page_context=slot+1;p->state=PROC_STATE_READY;p->exit_code=0;p->is_background=1;
    string_copy(p->path,path,sizeof(p->path));
    string_copy(p->args,args?args:"",sizeof(p->args));
    string_copy(p->cwd,parent_cwd&&!detached?parent_cwd:"",sizeof(p->cwd));
    struct KernelProcess* starter=current_process_record();
    env_drop(p->env);p->env=starter&&!detached?starter->env:0;env_keep(p->env);
    /* A C library program hands its arguments and open files over in its own memory
       (vendor/musl, posix.c): from then on the two share memory, as after mem_give. */
    if(starter&&!detached&&!starter->mem_group&&args&&args[0]=='@'&&args[1]=='s'&&args[2]=='d'&&args[3]=='x'&&args[4]==':')starter->mem_group=starter->pid;
    if(starter&&!detached)p->mem_group=starter->mem_group;
    /* Detached WM.BIN outlives the capturing command; it must neither write
       into its buffer nor keep term_exec_capture waiting. */
    task_set_data(slot+1,TASK_DATA_CAPTURE,detached?0:capture_at(task_current()));
    pty_inherit(slot+1,detached?0:task_current());
    if(task_create(slot+1,usable,128U*1024U,process_entry)) {
        desktop_release(slot+1);task_set_data(slot+1,TASK_DATA_CAPTURE,0);pty_release_owner(slot+1);
        guarded_stack_free(p->stack);p->stack=0;p->used=0;return -1;
    }
    g_next_pid=g_next_pid==0x7fffffff?0:g_next_pid+1;
    return p->pid;
}

int users_spawn_as(const char* path,const char* args,u32 uid) {
    u32 caller,groups;
    if(!users_identity(&caller,&groups)||!(groups&1U)||!users_uid_exists(uid))return -1;
    /* No child can run with its supervisor's identity between spawn and set. */
    task_kernel_enter();
    int pid=kernel_api_proc_spawn(path,args,1);
    if(pid>0){
        int slot=find_process_slot_by_pid(pid);
        if(slot>=0){
            struct KernelProcess* p=process_at(slot);
            p->mem_group=0;  /* another user's program sees no memory of this one */
            p->cwd[0]=0;  /* starts in the new user's home, with the variables of the system */
            env_drop(p->env);p->env=0;
        }
        /* A service started from a remote shell outlives that connection. */
        if(slot>=0)task_set_data(slot+1,TASK_DATA_PTY,0);
        if(slot<0||task_set_uid(slot+1,uid)){
            /* Never leave a failed identity transition runnable as _system. */
            (void)kernel_api_proc_kill(pid);
            pid=-1;
        }
    }
    task_kernel_leave();
    return pid;
}

/* As another user, with the variables of the system and that user's home as current folder.
   on: a task whose console and screen it uses instead of those of the caller; -1: the caller's. */
static int spawn_user(const char* path,const char* args,u32 uid,int on) {
    task_kernel_enter();
    int pid=kernel_api_proc_spawn(path,args,1),slot=pid>0?find_process_slot_by_pid(pid):-1;
    int bad=slot<0;
    if(!bad) {
        struct KernelProcess* p=process_at(slot);
        p->cwd[0]=0;env_drop(p->env);p->env=0;
        if(on>=0) {
            desktop_release(slot+1);bad=desktop_inherit(slot+1,on);
            /* Not its capture: what is asked must be seen. */
            pty_inherit(slot+1,on);task_set_data(slot+1,TASK_DATA_CAPTURE,0);
        }
        if(task_set_uid(slot+1,uid))bad=1;
        if(bad)(void)kernel_api_proc_kill(pid);
    }
    task_kernel_leave();
    return bad?-1:pid;
}
int users_spawn_app(const char* path,const char* args,u32 auid) {return spawn_user(path,args,auid,-1);}
int users_spawn_on(const char* path,const char* args,u32 uid,int on) {return spawn_user(path,args,uid,on);}

int kernel_api_proc_kill(int pid) {
    int slot=find_process_slot_by_pid(pid),capacity=PROCESS_CAPACITY;
    if(slot<0)return -1;
    u8* selected=kernel_api_mem_alloc((usize)capacity);
    if(!selected)return -1;
    memory_clear(selected,(usize)capacity);selected[slot]=1;
    for(int pass=0;pass<capacity;pass++){
        int changed=0;
        for(int i=0;i<capacity;i++) {
            struct KernelProcess* p=process_at(i);
            if(!p||!p->used||selected[i])continue;
            for(int j=0;j<capacity;j++)if(selected[j]&&p->parent_pid==process_at(j)->pid){
                selected[i]=1;changed=1;break;
            }
        }
        if(!changed)break;
    }
    for(int i=0;i<capacity;i++)if(selected[i]&&(!desktop_can_terminate(i+1)||!users_can_control(i+1))){
        kernel_api_mem_free(selected);return -1;
    }
    for(int i=0;i<capacity;i++)if(selected[i])task_request_terminate(i+1);
    kernel_api_mem_free(selected);return 0;
}

int task_terminate_ready(int id) {
    int pid=process_at(id-1)->pid;
    for(int i=0;i<PROCESS_CAPACITY;i++)if(process_at(i)&&process_at(i)->used&&process_at(i)->parent_pid==pid)return 0;
    return 1;
}
void task_terminate_cleanup(int id) {
    int slot=id-1,pid=process_at(slot)->pid;
    process_at(slot)->state = PROC_STATE_EXITED;
    process_at(slot)->exit_code = 1;
    process_at(slot)->used = 0;
    desktop_release(slot+1);
    if(g_keyboard_owner==pid)reset_keyboard_parser_state();
    task_set_data(slot+1,TASK_DATA_CAPTURE,0);
    pty_release_owner(slot+1);
    net_transport_release_owner(slot+1);ipc_release_owner(slot+1);
    usb_api_release_owner(slot+1);
    kernel_api_lib_release_owner(slot+1);
    kernel_api_mem_release_owner(pid);
    env_drop(process_at(slot)->env);process_at(slot)->env=0;
    kernel_api_mem_free(process_at(slot)->image);process_at(slot)->image=0;
    /* A ring 3 app killed while it ran: its frames lived on the dead stack. */
    task_set_data(slot+1,TASK_DATA_RING3,0);
    task_set_data(slot+1,TASK_DATA_RING0,0);
    guarded_stack_free(process_at(slot)->user_stack);process_at(slot)->user_stack=0;
    /* The active kernel stack is reclaimed when this slot is reused. */
    if(id!=task_current()) {guarded_stack_free(process_at(slot)->stack);process_at(slot)->stack=0;}
}

int kernel_api_proc_list(usize index, struct ProcessInfo* out_info) {
    if(!task_storage_busy())task_reap_resources();
    usize seen = 0;
    int i;

    if (!out_info) {
        return 0;
    }

    for (i = 0; i < PROCESS_CAPACITY; i++) {
        if (!process_at(i)||!process_at(i)->used) {
            continue;
        }

        if (seen == index) {
            out_info->pid = process_at(i)->pid;
            out_info->ppid = process_at(i)->parent_pid;
            out_info->state = i+1==task_current()?PROC_STATE_RUNNING:PROC_STATE_READY;
            out_info->exit_code = process_at(i)->exit_code;
            out_info->is_background = process_at(i)->is_background;
            string_copy(out_info->path, process_at(i)->path, sizeof(out_info->path));
            string_copy(out_info->args, process_at(i)->args, sizeof(out_info->args));
            return 1;
        }
        seen++;
    }

    return 0;
}

int kernel_api_proc_getpid(void) {
    return g_current_pid;
}
int users_task_for_pid(int pid){int slot=find_process_slot_by_pid(pid);return slot<0?-1:slot+1;}

int kernel_api_system_usage(struct SystemUsage* out, usize size) {
    /* Programs from before the last field was added pass a smaller size. */
    if(!out||size<__builtin_offsetof(struct SystemUsage,processors))return -1;
    if(!task_storage_busy())task_reap_resources();
    struct SystemUsage usage={0};
    heaps_init();heap_initialize(&g_kheap);
    for(unsigned h=0;h<HEAP_COUNT;h++)usage.heap_total+=heap_at(h)->size;
    for(unsigned h=0;h<HEAP_COUNT;h++)for(struct HeapBlock* b=heap_at(h)->first;b;b=b->next) {
        if(b->magic!=HEAP_BLOCK_MAGIC)return -1;
        usage.heap_metadata+=sizeof(*b);
        if(b->used){usage.heap_used+=b->size;usage.allocations++;}
        else {usage.heap_free+=b->size;if(b->size>usage.heap_largest_free)usage.heap_largest_free=b->size;}
    }
    for(unsigned h=0;h<USER_REGIONS;h++) {
        const struct UserPages* r=&g_user[h];
        if(!r->count)continue;
        usize table=r->base-(usize)r->page;
        usage.heap_total+=table+(usize)r->count*UP_PAGE;usage.heap_metadata+=table;usage.heap_free+=(usize)r->free_pages*UP_PAGE;
        for(u32 at=0;at<r->count;at+=up_length(r,at)) {
            const struct UserPage* p=&r->page[at];usize bytes=(usize)up_length(r,at)*UP_PAGE;
            if(p->kind==UP_FREE){if(bytes>usage.heap_largest_free)usage.heap_largest_free=bytes;}
            else {usage.heap_used+=bytes;usage.allocations+=up_blocks(r,at);}
        }
    }
    for(int i=0;i<PROCESS_CAPACITY;i++)if(process_at(i)&&process_at(i)->used)usage.process_count++;
    /* Allocated slots, not a hard maximum; spawning can grow this value. */
    usage.process_capacity=PROCESS_CAPACITY;
    usage.uptime_ms=uptime_ms();usage.scheduler_ticks=task_ticks();usage.preemptions=task_preemptions();
    usage.processors=(u32)cpus_count();
    if(size>=sizeof(usage)){*out=usage;return 0;}
    for(usize i=0;i<__builtin_offsetof(struct SystemUsage,processors);i++)((u8*)out)[i]=((const u8*)&usage)[i];
    return 0;
}

int kernel_api_proc_usage(int pid,struct ProcessUsage* out,usize size) {
    if(!out || size<sizeof(*out))return -1;
    int slot=find_process_slot_by_pid(pid);
    if(slot<0)return -1;
    struct ProcessUsage usage={0};usage.pid=pid;usage.ticks_per_second=100;
    if(task_usage(slot+1,&usage.cpu_ticks,&usage.scheduler_ticks,&usage.generation))return -1;
    kernel_api_owned_usage(pid,&usage);
    usage.stack_reserved_bytes=kernel_api_allocation_size(process_at(slot)->stack);
    usage.image_reserved_bytes=kernel_api_allocation_size(process_at(slot)->image);
    *out=usage;return 0;
}

usize kernel_api_allocation_size(void* pointer) {
    struct UserPages* r=user_region(pointer);
    if(r)return up_size(r,pointer);
    struct HeapBlock* b=heap_find_pointer(heap_of(pointer),pointer);
    return b&&b->used?b->size:0;
}
/* The block outlives the program that caused it. */
void kernel_api_mem_disown(void* pointer) {
    struct UserPages* r=user_region(pointer);
    if(r){(void)up_set_owner(r,pointer,0,0);return;}
    struct HeapBlock* b=heap_find_pointer(heap_of(pointer),pointer);
    if(b)b->owner_pid=0;
}
void kernel_api_owned_usage(int pid,struct ProcessUsage* out) {
#ifdef SDOS_X86_64
    out->heap_owned_bytes+=paging_reserve_used(pid);
#endif
    for(unsigned h=0;h<HEAP_COUNT;h++)for(struct HeapBlock* b=heap_at(h)->first;b;b=b->next)if(b->used&&b->owner_pid==pid) {
        out->heap_owned_bytes+=b->size;out->heap_allocations++;
    }
    for(unsigned h=0;h<USER_REGIONS;h++)for(u32 at=0;at<g_user[h].count;at+=up_length(&g_user[h],at))
        if(g_user[h].page[at].kind!=UP_FREE&&g_user[h].page[at].owner==pid) {
            out->heap_owned_bytes+=(usize)up_length(&g_user[h],at)*UP_PAGE;out->heap_allocations+=up_blocks(&g_user[h],at);
        }
}
/* ---- pages a program has blocked (KernelApi.mem_protect) ---------------
   One entry per page. They are normal again before their block returns to the
   heap: its free lists and headers live in that memory. */
#define BLOCKED_PAGES_MAX 8192U
#define BLOCKED_BYTES_MAX (1024U*1024U)   /* larger requests are not guards */
struct BlockedPage { usize page; void* block; };
static int block_owner(void* pointer) {
    struct UserPages* r=user_region(pointer);
    return r?up_owner(r,pointer):((struct HeapBlock*)pointer-1)->owner_pid;
}
static struct BlockedPage* g_blocked;
static usize g_blocked_count,g_blocked_capacity;
__attribute__((weak)) int paging_guard_page(unsigned long address,int guard);
static void blocked_remove(usize index) {
    (void)paging_guard_page((unsigned long)g_blocked[index].page,0);
    g_blocked[index]=g_blocked[--g_blocked_count];
}
static void blocked_release(void* pointer) {
    for(usize i=g_blocked_count;i--;)if(g_blocked[i].block==pointer)blocked_remove(i);
}
static int kernel_api_mem_protect(void* address,usize size,u32 mode) {
    if(mode==MEM_PROTECT_DEVICE) {
        usize first=(usize)address,past=first+size,heap_end=(usize)g_heap_base+g_heap_size;
        const usize page=sizeof(usize)==8?0x200000U:0x400000U;
        if(!paging_write_combine||!size||past<first||first<heap_end||((first|size)&(page-1U)))return -1;
        return paging_write_combine((unsigned long)first,(unsigned long)size);
    }
    if(!paging_guard_page||mode>MEM_PROTECT_RESUME)return -1;
    if(mode>=MEM_PROTECT_SUSPEND) {
        for(usize i=0;i<g_blocked_count;i++)if(block_owner(g_blocked[i].block)==g_current_pid)
            (void)paging_guard_page((unsigned long)g_blocked[i].page,mode==MEM_PROTECT_RESUME);
        return 0;
    }
    usize start=(usize)address,end=start+size;
    if(((start|size)&4095U)||end<start)return -1;
    for(usize i=g_blocked_count;i--;)
        if(g_blocked[i].page>=start&&g_blocked[i].page<end&&block_owner(g_blocked[i].block)==g_current_pid)blocked_remove(i);
    if(mode==MEM_PROTECT_NONE||!size)return 0;
#ifdef SDOS_X86_64
    if(ring3_in_use(start,size))return -1;
#endif
    if(size>BLOCKED_BYTES_MAX||g_current_pid<=0)return -1;
    struct UserPages* r=user_region(address);void* block;usize room;
    if(r){block=up_run_of(r,address);room=up_size(r,block);}
    else {
        struct HeapBlock* b=heap_of(address)->first;
        while(b&&b->next&&(usize)b->next<=start)b=b->next;
        if(!b||!b->used)return -1;
        block=b+1;room=b->size;
    }
    if(!block||block_owner(block)!=g_current_pid||start<(usize)block||end>(usize)block+room)return -1;
    usize pages=size/4096U;
    if(g_blocked_count+pages>g_blocked_capacity) {
        usize capacity=g_blocked_capacity?g_blocked_capacity*2U:512U;
        struct BlockedPage* grown=capacity>BLOCKED_PAGES_MAX?0:kernel_api_mem_realloc(g_blocked,capacity*sizeof(*grown));
        if(!grown||g_blocked_count+pages>capacity){if(grown){g_blocked=grown;g_blocked_capacity=capacity;}return -1;}
        g_blocked=grown;g_blocked_capacity=capacity;
    }
    for(usize page=start;page<end;page+=4096U) {
        if(paging_guard_page((unsigned long)page,1))return -1;
        g_blocked[g_blocked_count++]=(struct BlockedPage){page,block};
    }
    return 0;
}

static int kernel_api_mem_give(void* memory,int pid) {
    struct UserPages* r=memory?user_region(memory):0;
    struct HeapBlock* b=memory&&!r?heap_find_pointer(heap_of(memory),memory):0;
    int slot=find_process_slot_by_pid(pid);
    if((r?!up_size(r,memory):!b||!b->used)||g_current_pid<=0||block_owner(memory)!=g_current_pid||slot<0||process_at(slot)->thread_owner)return -1;
    for(usize i=0;i<g_blocked_count;i++)if(g_blocked[i].block==memory)return -1;
    struct KernelProcess* to=process_at(slot);
    /* A small block takes its page along, with other blocks of the giver: only to itself or
       inside its group, where the memory stays until the last one ends. */
    int from=find_process_slot_by_pid(g_current_pid);
    if(r&&up_size(r,memory)<=UP_SMALL&&pid!=g_current_pid&&
       (from<0||!to->mem_group||process_at(from)->mem_group!=to->mem_group))return -1;
    if(!to->mem_group)to->mem_group=pid;
    if(r)return up_set_owner(r,memory,pid,to->mem_group);
    b->owner_pid=pid;b->group=to->mem_group;
    return 0;
}

/* Other programs still use memory that was given to one that ends (or crashed): the next one of
   the group gets it. Freed under them, the heap would reuse it, even for page tables. */
static void given_inherit(int pid) {
    int slot=find_process_slot_by_pid(pid),group=0,heir=0;
    if(slot>=0&&!process_at(slot)->thread_owner)group=process_at(slot)->mem_group;
    else for(int i=0;i<PROCESS_CAPACITY;i++) {   /* a terminated one is no longer "used" */
        struct KernelProcess* p=process_at(i);
        if(p&&!p->used&&p->pid==pid&&!p->thread_owner)group=p->mem_group;
    }
    if(!group)return;
    for(int i=0;i<PROCESS_CAPACITY&&!heir;i++) {
        struct KernelProcess* p=process_at(i);
        if(p&&p->used&&!p->thread_owner&&p->pid!=pid&&p->mem_group==group&&!task_termination_requested(i+1))heir=p->pid;
    }
    if(!heir)return;
    for(unsigned h=0;h<HEAP_COUNT;h++)for(struct HeapBlock* b=heap_at(h)->first;b;b=b->next)
        if(b->used&&b->owner_pid==pid&&b->group==group)b->owner_pid=heir;
    for(unsigned h=0;h<USER_REGIONS;h++)for(u32 at=0;at<g_user[h].count;at+=up_length(&g_user[h],at))
        if(g_user[h].page[at].kind!=UP_FREE&&g_user[h].page[at].owner==pid&&g_user[h].page[at].group==group)up_page_owner(&g_user[h],at,heir,group);
}
#ifdef SDOS_VIEWS
int kernel_api_shares_memory(int pid,int owner) {
    if(owner<-1)owner=owner==UP_EVERYONE?pid:-owner-1;
    if(pid<=0||owner<=0)return 0;
    if(pid==owner)return 1;
    int a=find_process_slot_by_pid(pid),b=find_process_slot_by_pid(owner);
    return a>=0&&b>=0&&process_at(a)->mem_group&&process_at(a)->mem_group==process_at(b)->mem_group;
}
int kernel_api_program_chunk(unsigned long address) {
    for(unsigned h=0;h<USER_REGIONS;h++)
        if(g_user[h].count&&address+0x200000UL>g_user[h].base&&address<g_user[h].base+(usize)g_user[h].count*UP_PAGE)return 1;
    return 0;
}
unsigned kernel_api_program_seen(unsigned long address,int pid,unsigned long long seen[8]) {
    unsigned count=0;int last=0,last_group=0,may=0;
    int slot=find_process_slot_by_pid(pid),group=slot>=0?process_at(slot)->mem_group:0;
    for(unsigned i=0;i<8U;i++)seen[i]=0;
    for(unsigned h=0;h<USER_REGIONS;h++) {
        const struct UserPages* r=&g_user[h];
        for(unsigned i=0;r->count&&i<512U;i++) {
            unsigned long at=address+i*4096UL;
            if(!up_contains(r,(const void*)at))continue;
            const struct UserPage* p=&r->page[(at-r->base)/UP_PAGE];
            /* Given memory says itself which group may use it, also when its owner has just ended. */
            if(p->owner!=last||p->group!=last_group){last=p->owner;last_group=p->group;may=kernel_api_shares_memory(pid,last)||(last>0&&last_group&&last_group==group);}
            if(may){seen[i/64U]|=1ULL<<(i%64U);count++;}
        }
    }
    return count;
}
int kernel_api_program_page(unsigned long address,int pid) {
    int slot=find_process_slot_by_pid(pid),group=slot>=0?process_at(slot)->mem_group:0;
    for(unsigned h=0;h<USER_REGIONS;h++) {
        if(!up_contains(&g_user[h],(const void*)address))continue;
        const struct UserPage* p=&g_user[h].page[(address-g_user[h].base)/UP_PAGE];
        return kernel_api_shares_memory(pid,p->owner)||(p->owner>0&&p->group&&p->group==group);
    }
    return 0;
}
#endif
void kernel_api_page_aliased(unsigned long address,int change) {
#ifdef SDOS_X86_64
    for(unsigned h=0;h<USER_REGIONS;h++)
        if(up_contains(&g_user[h],(const void*)address))g_user[h].page[(address-g_user[h].base)/UP_PAGE].aliases+=(u32)change;
#else
    (void)address;(void)change;
#endif
}
void kernel_api_memory_kept(void) {
    static u32 last;
    u32 now=task_millis();
    /* Looking through the whole table is slow; while something waits for a long call, not each time. */
    if(now-last<50U)return;
    for(unsigned h=0;h<USER_REGIONS;h++)if(g_user[h].kept){last=now;up_kept(&g_user[h]);}
}
void kernel_api_mem_release_owner(int pid) {
    if(pid<=0)return;
    heaps_init();given_inherit(pid);
    for(usize i=g_blocked_count;i--;)if(block_owner(g_blocked[i].block)==pid)blocked_remove(i);
#ifdef SDOS_X86_64
    paging_reserve_release_owner(pid);
#endif
#ifdef SDOS_VIEWS
    for(int i=0;i<PROCESS_CAPACITY;i++) {
        struct KernelProcess* p=process_at(i);
        if(!p||p->pid!=pid)continue;
        if(p->view){paging_view_destroy(p->view);p->view=0;}
#ifdef SDOS_X86_64
        if(!p->window)continue;
        if(paging_window_shown()==p->window)paging_window(0);
        p->window=0;
#endif
    }
#endif
    for(unsigned h=0;h<HEAP_COUNT;h++)heap_release_owner_core(heap_at(h),pid);
    for(unsigned h=0;h<USER_REGIONS;h++){up_release_owner(&g_user[h],pid);if(g_user[h].kept)up_kept(&g_user[h]);}
}
/* Memory CPL 3 code may use (see heaps_init). */
static void* low_alloc(usize size) {
    /* Never above 4 GiB: the kernel's drivers get memory here when its heap is full. */
    if(g_user[0].count){void* low=up_alloc(&g_user[0],size,0);return low?low:up_alloc(&g_user[1],size,0);}
    void* p=g_xheap.size?heap_alloc_core(&g_xheap,size):0;
    return p?p:heap_alloc_core(&g_kheap,size);
}
static void* kernel_api_owned_alloc(usize size,int owner) {
    heaps_init();
    if(g_user[0].count)return program_alloc(size,owner);
    void* p=0;
    if(size>=HEAP_LARGE) {
        p=g_xheap.size?heap_alloc_core(&g_xheap,size):0;
        for(unsigned i=0;!p&&i<HIGH_HEAPS&&g_high[i].size;i++)p=heap_alloc_core(&g_high[i],size);
    }
    if(!p)p=low_alloc(size);
    if(p&&owner>0)((struct HeapBlock*)p-1)->owner_pid=owner;
    return p;
}
/* For the kernel, to be used by the program that runs. */
void* kernel_api_user_mem_alloc(usize size) {return kernel_api_owned_alloc(size,UP_HELD(g_current_pid));}
void* kernel_api_shared_mem_alloc(usize size) {return kernel_api_owned_alloc(size,UP_EVERYONE);}
/* Code and data of a program or library, below 2 GiB (see g_xheap). */
void* kernel_api_image_alloc(usize size) {
    heaps_init();
#ifndef SDOS_VIEWS
    return low_alloc(size);
#else
    return g_user[0].count?up_alloc(&g_user[0],size,UP_HELD(g_current_pid)):heap_alloc_core(&g_kheap,size);
#endif
}
void* kernel_api_user_alloc(usize size) {
    return kernel_api_owned_alloc(size,task_in_user_api()?g_current_pid:0);
}
/* Not the memory of the kernel, and not what it has in the heap of programs for itself. */
static int user_may_free(void* pointer) {
    if(!task_in_user_api()||g_current_pid<=0)return 1;
    struct UserPages* r=user_region(pointer);
    if(r) {
        if(!up_size(r,pointer)||up_owner(r,pointer)<=0)return 0;
#ifdef SDOS_VIEWS
        /* Ring 0 programs run drivers' code too, which frees what it got while another one ran. */
        if(ring3_task_active())return kernel_api_program_page((unsigned long)pointer,g_current_pid);
#endif
        return 1;
    }
    struct HeapBlock* b=heap_find_pointer(heap_of(pointer),pointer);
    return b&&!g_user[0].count&&b->owner_pid>0;
}
void* kernel_api_user_realloc(void* pointer,usize size) {
    if(!pointer)return kernel_api_user_alloc(size);
    return user_may_free(pointer)?kernel_api_mem_realloc(pointer,size):0;
}
void kernel_api_user_free(void* pointer) {
    if(pointer&&user_may_free(pointer))kernel_api_mem_free(pointer);
}

void* kernel_api_mem_alloc(usize size) {
    heaps_init();
    void* p=heap_alloc_core(&g_kheap,size);
    return p?p:low_alloc(size);
}

void* kernel_api_table_alloc(usize size) {
    heaps_init();
    return heap_alloc_core(&g_kheap,size);
}

/* A quarter of the kernel heap, at most 32 MiB. Never the user heap: programs
   could read other users' files there. */
extern void disk_cache_start(void* memory, usize size) __attribute__((weak));
extern void disk_lazy_start(void* memory, usize size) __attribute__((weak));
void kernel_api_start_disk_cache(void) {
    heaps_init();
    usize size=g_kheap.size/4U;
    if(size>32U*HEAP_MIB)size=32U*HEAP_MIB;
    if(!disk_cache_start||size<HEAP_MIB)return;
    void* memory=heap_alloc_core(&g_kheap,size);
    if(memory)disk_cache_start(memory,size);
    size/=4U;
    memory=disk_lazy_start&&size>=HEAP_MIB?heap_alloc_core(&g_kheap,size):0;
    if(memory)disk_lazy_start(memory,size);
}

void kernel_api_mem_free(void* pointer) {
    if(!pointer)return;
    if(g_blocked_count)blocked_release(pointer);
    struct UserPages* r=user_region(pointer);
    if(r)(void)up_free(r,pointer);
    else heap_free_core(heap_of(pointer),pointer);
}

void* kernel_api_mem_realloc(void* pointer, usize size) {
    if(!pointer)return kernel_api_mem_alloc(size);
    if(g_blocked_count)blocked_release(pointer);
    struct UserPages* region=user_region(pointer);
    if(region) {
        usize old=up_size(region,pointer);int owner=up_owner(region,pointer),group;
        if(!old)return 0;
        if(!size){(void)up_free(region,pointer);return 0;}
        if(!up_resize(region,pointer,size))return pointer;
        void* moved=program_alloc(size,owner);
        if(!moved)return 0;
        group=up_group(region,pointer);
        if(group)(void)up_set_owner(user_region(moved),moved,owner,group);
        memory_copy(moved,pointer,old<size?old:size);
        (void)up_free(region,pointer);
        return moved;
    }
    struct Heap* h=heap_of(pointer);
    void* r=heap_realloc_core(h,pointer,size);
    if(!r&&size) {
        /* Its heap is full: move the block to another one. */
        struct HeapBlock* b=heap_find_pointer(h,pointer);
        if(b&&b->used&&(r=h==&g_kheap?low_alloc(size):kernel_api_user_mem_alloc(size))!=0) {
            if(!user_region(r)){((struct HeapBlock*)r-1)->owner_pid=b->owner_pid;((struct HeapBlock*)r-1)->group=b->group;}
            memory_copy(r,pointer,b->size<size?b->size:size);
            heap_free_core(h,pointer);
        }
    }
    return r;
}

int kernel_api_rtc_get_time(struct RtcDateTime* out_time) {
    return rtc_snapshot(out_time,cmos_read);
}

int kernel_api_rtc_set_time(const struct RtcDateTime* in_time) {
    struct RtcDateTime t;
    u8 reg_b;
    u8 use_binary;

    if (!in_time) {
        return -1;
    }

    if (in_time->month < 1 || in_time->month > 12 ||
        in_time->day < 1 || in_time->day > 31 ||
        in_time->hour > 23 || in_time->minute > 59 || in_time->second > 59) {
        return -1;
    }

    t = *in_time;
    reg_b = cmos_read(0x0B);
    use_binary = (u8)((reg_b & 0x04) != 0);

    cmos_write(0x0B, (u8)(reg_b | 0x80));

    if ((reg_b & 0x02) == 0) {
        u8 pm = (u8)(t.hour >= 12);
        u8 h12 = (u8)(t.hour % 12);
        if (h12 == 0) {
            h12 = 12;
        }
        t.hour = h12;
        if (pm) {
            t.hour = (u8)(t.hour | 0x80);
        }
    }

    if (!use_binary) {
        t.second = bin_to_bcd(t.second);
        t.minute = bin_to_bcd(t.minute);
        t.hour = (u8)((t.hour & 0x80) | bin_to_bcd((u8)(t.hour & 0x7F)));
        t.day = bin_to_bcd(t.day);
        t.month = bin_to_bcd(t.month);
        t.year = bin_to_bcd(t.year);
    }

    cmos_write(0x00, t.second);
    cmos_write(0x02, t.minute);
    cmos_write(0x04, t.hour);
    cmos_write(0x07, t.day);
    cmos_write(0x08, t.month);
    cmos_write(0x09, t.year);

    cmos_write(0x0B, reg_b);
    return 0;
}

int kernel_api_net_get_info(struct NetInfo* out_info) {
    u8 mac[6] = {0};
    u8 i;

    if (!out_info) {
        return -1;
    }

    out_info->available = net_is_ready();
    out_info->rx_packets = net_get_rx_count();
    out_info->tx_packets = net_get_tx_count();
    net_get_mac(mac);
    for (i = 0; i < 6; i++) {
        out_info->mac[i] = mac[i];
    }

    return 0;
}

int kernel_api_net_send_test(void) {
    return net_send_test_frame();
}

void kernel_api_net_poll(void) {
    net_poll();
}

int kernel_api_net_resolve_host(const char* host, u8 out_ip[4]) {
    return net_resolve_host(host, out_ip);
}

int kernel_api_net_ping_host(const char* host, u32 timeout_ms, u32* out_rtt_ms, u8 out_ip[4], u8* out_ttl) {
    return net_ping_host(host, timeout_ms, out_rtt_ms, out_ip, out_ttl);
}

int kernel_api_net_get_debug(struct NetDebugInfo* out_debug) {
    return net_get_debug(out_debug);
}

int kernel_api_net_http_get(const char* url, char* out_data, usize out_size, usize* out_len) {
    return net_http_get(url, out_data, out_size, out_len);
}

int kernel_api_net_tcp_connect(const char* host, u16 port, u32 timeout_ms) {
    return net_tcp_connect(host, port, timeout_ms);
}

int kernel_api_net_tcp_send(const void* data, usize len) {
    return net_tcp_send(data, len);
}

int kernel_api_net_tcp_recv(void* data, usize max_len, usize* out_len, u32 timeout_ms) {
    return net_tcp_recv(data, max_len, out_len, timeout_ms);
}

int kernel_api_net_tcp_close(void) {
    return net_tcp_close();
}

#define CAPTURE_MAX (4U*1024U*1024U)
int kernel_api_term_exec_capture(const char* command,char* data,usize size,usize* length) {
    if(!command || !data || size<2 || !length)return -1;
    char args[CMDLINE_MAX];usize n=3,i=0;
    args[0]='-';args[1]='c';args[2]=' ';
    while(command[i] && n+1<sizeof(args))args[n++]=command[i++];
    if(command[i])return -1;
    args[n]=0;data[0]=0;*length=0;
    int id=task_current();
    /* Children write while their own CR3 is live: the caller's buffer may sit
       in its private app window, so capture into identity-mapped heap. */
    if(size>CAPTURE_MAX)size=CAPTURE_MAX;                  /* it is kernel memory */
    struct Capture* capture=kernel_api_mem_alloc(sizeof(*capture)+size);
    if(!capture)return -1;
    capture->data=(char*)(capture+1);capture->capacity=size;capture->length=0;capture->data[0]=0;
    struct Capture* previous=capture_at(id);
    task_set_data(id,TASK_DATA_CAPTURE,capture);
    int pid=kernel_api_proc_spawn(TERMINAL_APP_PATH,args,1);
    task_set_data(id,TASK_DATA_CAPTURE,previous);
    if(pid<0){kernel_api_mem_free(capture);return -1;}
    for(;;) {
        int live=0;
        for(int t=1;t<task_capacity();t++)if(task_live(t) && capture_at(t)==capture)live=1;
        if(!live)break;
        wait_round(2);
    }
    memory_copy(data,capture->data,capture->length+1U);
    *length=capture->length;
    kernel_api_mem_free(capture);
    return 0;
}

int kernel_api_run_bin(const char* path) {
    return kernel_api_run_bin_with_args(path, "");
}

int kernel_api_run_bin_with_args(const char* path, const char* args) {
    int pid;
    if (!path || path[0] == 0) {
        return -1;
    }
    pid = kernel_api_proc_spawn(path, args, 1);
    if(pid>0)while(find_process_slot_by_pid(pid)>=0)wait_round(2);
    return (pid < 0) ? -1 : 0;
}

const char* kernel_api_get_command_line(void) {
    int id=task_current();
    return id?process_at(id-1)->args:g_current_cmdline;
}

char kernel_api_read_char(void) {
    return api_read_char_impl();
}

char kernel_api_read_char_nonblock(void) {
    char c;
    usize guard = 0;

    kernel_api_yield();
    int remote=pty_read_key();
    if(remote>=0)return (char)remote;
    /* Keys typed by the remote debugger (remote_dbg.c). */
    char injected=remote_dbg_take_key?remote_dbg_take_key():0;
    if(injected){
        if(desktop_active())desktop_input_key(injected);
        else return injected;
    }
    if(desktop_active()) {
        desktop_pump();
        return (char)desktop_key();
    }

    if (g_pending_key != 0) {
        c = g_pending_key;
        g_pending_key = 0;
    } else {
        c = 0;
        while (guard < PS2_INPUT_DRAIN_LIMIT) {
            c = poll_input_once();
            if (c != 0) {
                break;
            }
            if (!mouse_driver_input_waiting(0)) {
                break;
            }
            guard++;
        }
    }
    if (c != 0) {
        return c;
    }
    run_one_background_process();
    net_poll();
    return 0;
}

const struct KernelApi* kernel_api_get_table(void) {
    return &g_kernel_api;
}
/* The gated table apps receive; core/ring3 dispatches syscalls through it. */
const struct KernelApi* kernel_api_user_table(void) {
    return &g_user_api;
}
