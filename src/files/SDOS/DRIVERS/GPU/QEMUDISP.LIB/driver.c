#include "gpudisp.h"
#include "gpudisp_hw.h"

#define GPU_MAX_OUTPUTS 16U
#define GPU_MAX_WIDTH 4096U
#define GPU_MAX_HEIGHT 2048U
#define DISPI 0x500U
#define REG_ID 0U
#define REG_WIDTH 1U
#define REG_HEIGHT 2U
#define REG_BPP 3U
#define REG_ENABLE 4U
#define REG_BANK 5U
#define REG_VWIDTH 6U
#define REG_VHEIGHT 7U
#define REG_XOFFSET 8U
#define REG_YOFFSET 9U
#define REG_MEMORY 10U
#define ENABLE_LFB 0x41U

struct GpuDevice {
    struct GpuDisplayOutput info;
    volatile unsigned char *mmio, *framebuffer;
    unsigned int framebuffer_base, framebuffer_size, mmio_base, mmio_size;
    unsigned int bdf;
    unsigned char revision;
};
static struct GpuDevice devices[GPU_MAX_OUTPUTS];
static unsigned int output_count;
static int enumerated, enumeration_status;

static unsigned short reg_read(struct GpuDevice *d, unsigned int reg) {
    return gpu_read16(d->mmio, DISPI + 2U * reg);
}
static void reg_write(struct GpuDevice *d, unsigned int reg, unsigned int value) {
    gpu_write16(d->mmio, DISPI + 2U * reg, (unsigned short)value);
}
static int valid_id(unsigned int id) { return id >= 0xb0c0U && id <= 0xb0c5U; }
static void blank(struct GpuDevice *d, int disabled) {
    /* Reset defaults select monochrome ports, outside BAR2's remapped range.
       Select color ports locally before resetting the attribute flip-flop.
       secondary-vga has no BIOS to unblank it. Never use global legacy I/O. */
    gpu_write8(d->mmio, 0x402, (unsigned char)(gpu_read8(d->mmio, 0x40c) | 1U));
    (void)gpu_read8(d->mmio, 0x41a);
    gpu_write8(d->mmio, 0x400, disabled ? 0 : 0x20);
    (void)gpu_read8(d->mmio, 0x41a);
}

static int bar(unsigned int bdf, unsigned int off, unsigned int *base,
               unsigned int *length) {
    unsigned int low = gpu_pci_read(bdf, off), mask, high = 0;
    if (!low || low == ~0U || (low & 1U) || ((low & 6U) != 0 && (low & 6U) != 4))
        return 0;
    if ((low & 6U) == 4) {
        high = gpu_pci_read(bdf, off + 4);
        if (high) return 0;
    }
    gpu_pci_write(bdf, off, ~0U);
    if ((low & 6U) == 4) gpu_pci_write(bdf, off + 4, ~0U);
    mask = gpu_pci_read(bdf, off) & ~15U;
    if ((low & 6U) == 4) high = gpu_pci_read(bdf, off + 4);
    gpu_pci_write(bdf, off, low);
    if ((low & 6U) == 4) gpu_pci_write(bdf, off + 4, 0);
    if (!mask || ((low & 6U) == 4 && high != ~0U)) return 0;
    *base = low & ~15U;
    *length = ~mask + 1U;
    return *base >= 0x100000U && *length && !(*length & (*length - 1U)) &&
        !(*base & (*length - 1U)) && *length - 1U <= ~0U - *base;
}
static int overlaps(unsigned int a, unsigned int n, unsigned int b, unsigned int m) {
    return a <= b ? b - a < n : a - b < m;
}
static int mode_valid(const struct GpuDevice *d, unsigned int w, unsigned int h) {
    return w >= 320U && !(w & 7U) && w <= GPU_MAX_WIDTH &&
        h >= 200U && h <= GPU_MAX_HEIGHT && h <= d->info.framebuffer_bytes / (w * 4U);
}
static int mode_matches(struct GpuDevice *d, unsigned int w, unsigned int h) {
    return (gpu_read8(d->mmio, 0x400) & 0x20U) &&
        (reg_read(d, REG_ENABLE) & ENABLE_LFB) == ENABLE_LFB &&
        reg_read(d, REG_WIDTH) == w && reg_read(d, REG_HEIGHT) == h &&
        reg_read(d, REG_BPP) == 32 && reg_read(d, REG_VWIDTH) == w &&
        reg_read(d, REG_VHEIGHT) >= h && !reg_read(d, REG_XOFFSET) &&
        !reg_read(d, REG_YOFFSET);
}
static void name_output(struct GpuDisplayOutput *out, unsigned int bdf) {
    static const char hex[] = "0123456789abcdef";
    static const char prefix[] = "QEMU-00:00.0";
    for (unsigned int i = 0; i < sizeof(prefix); ++i) out->name[i] = prefix[i];
    out->name[5] = hex[(bdf >> 12) & 15U];
    out->name[6] = hex[(bdf >> 8) & 15U];
    out->name[8] = hex[(bdf >> 7) & 3U];
    out->name[9] = hex[(bdf >> 3) & 15U];
    out->name[11] = hex[bdf & 7U];
}
static void probe(unsigned int bdf, unsigned int class_revision) {
    struct GpuDevice candidate = {0};
    unsigned int fb, fb_size, mmio, mmio_size;
    unsigned short command = (unsigned short)gpu_pci_read(bdf, 4);
    GpuAddress flags = gpu_lock();
    /* Sizing only this secondary's BARs; all original values are restored. */
    gpu_pci_command(bdf, (unsigned short)(command & ~2U));
    int ok = bar(bdf, 0x10, &fb, &fb_size) && bar(bdf, 0x18, &mmio, &mmio_size);
    gpu_pci_command(bdf, command);
    gpu_unlock(flags);
    if (!ok || mmio_size < 4096U || mmio_size > 65536U || fb_size < 65536U ||
        fb_size > 256U * 1024U * 1024U || overlaps(fb, fb_size, mmio, mmio_size)) return;
    for (unsigned int i = 0; i < output_count; ++i) {
        struct GpuDevice *d = &devices[i];
        if (overlaps(fb, fb_size, d->framebuffer_base, d->framebuffer_size) ||
            overlaps(mmio, mmio_size, d->framebuffer_base, d->framebuffer_size) ||
            overlaps(fb, fb_size, d->mmio_base, d->mmio_size) ||
            overlaps(mmio, mmio_size, d->mmio_base, d->mmio_size)) return;
    }
    candidate.mmio = gpu_map(mmio, mmio_size);
    candidate.framebuffer = gpu_map(fb, fb_size);
    if (!candidate.mmio || !candidate.framebuffer) return;
    gpu_pci_command(bdf, (unsigned short)(command | 2U));
    unsigned int memory = reg_read(&candidate, REG_MEMORY);
    if (!valid_id(reg_read(&candidate, REG_ID)) || !memory || memory == 0xffffU) {
        gpu_pci_command(bdf, command);
        return;
    }
    candidate.info.size = sizeof(candidate.info);
    candidate.info.key = ((bdf >> 8) << 16) | (((bdf >> 3) & 31U) << 8) | (bdf & 7U);
    candidate.info.flags = GPUDISP_OUTPUT_VIRTUAL | GPUDISP_OUTPUT_MODESET;
    candidate.info.connected = 1;
    candidate.info.max_width = GPU_MAX_WIDTH;
    candidate.info.max_height = GPU_MAX_HEIGHT;
    candidate.info.framebuffer_bytes = memory << 16;
    if (candidate.info.framebuffer_bytes > fb_size) candidate.info.framebuffer_bytes = fb_size;
    candidate.framebuffer_base = fb;
    candidate.framebuffer_size = fb_size;
    candidate.mmio_base = mmio;
    candidate.mmio_size = mmio_size;
    candidate.bdf = bdf;
    candidate.revision = (unsigned char)class_revision;
    name_output(&candidate.info, bdf);
    unsigned int w = reg_read(&candidate, REG_WIDTH), h = reg_read(&candidate, REG_HEIGHT);
    if (mode_valid(&candidate, w, h) && mode_matches(&candidate, w, h)) {
        candidate.info.enabled = 1;
        candidate.info.width = w;
        candidate.info.height = h;
        candidate.info.pitch = w * 4U;
    }
    devices[output_count++] = candidate;
}
static int provider_refresh(void) {
    if (enumerated) return enumeration_status;
    enumerated = 1;
    for (unsigned int bus = 0; bus < 256U; ++bus) {
        for (unsigned int slot = 0; slot < 32U; ++slot) {
            unsigned int bdf = (bus << 8) | (slot << 3);
            if ((gpu_pci_read(bdf, 0) & 0xffffU) == 0xffffU) continue;
            unsigned int functions = (gpu_pci_read(bdf, 0x0c) & 0x800000U) ? 8U : 1U;
            for (unsigned int f = 0; f < functions; ++f) {
                unsigned int id = gpu_pci_read(bdf | f, 0);
                if (id != 0x11111234U) continue;
                unsigned int cr = gpu_pci_read(bdf | f, 8);
                /* Do not touch any VGA-class adapter, even another std-vga. */
                if ((cr >> 16) != 0x0380U || (gpu_pci_read(bdf | f, 0x0c) & 0x7f0000U)) continue;
                if (output_count == GPU_MAX_OUTPUTS) {
                    enumeration_status = GPUDISP_ERR_CAPACITY;
                    return enumeration_status;
                }
                probe(bdf | f, cr);
            }
        }
    }
    return GPUDISP_OK;
}
static unsigned int provider_count(void) { return output_count; }
static int provider_info(unsigned int index, struct GpuDisplayOutput *out) {
    if (index >= output_count || !out) return GPUDISP_ERR_ARGUMENT;
    *out = devices[index].info;
    return GPUDISP_OK;
}
static int provider_check_mode(unsigned int index, unsigned int w, unsigned int h) {
    if (index >= output_count) return GPUDISP_ERR_ARGUMENT;
    return mode_valid(&devices[index], w, h) ? GPUDISP_OK : GPUDISP_ERR_MODE;
}
static int provider_set_mode(unsigned int index, unsigned int w, unsigned int h, int enabled) {
    if (index >= output_count) return GPUDISP_ERR_ARGUMENT;
    struct GpuDevice *d = &devices[index];
    if (!valid_id(reg_read(d, REG_ID))) return GPUDISP_ERR_DEVICE;
    if (!enabled) {
        reg_write(d, REG_ENABLE, 0);
        if (reg_read(d, REG_ENABLE) & 1U) return GPUDISP_ERR_DEVICE;
        blank(d, 1);
        d->info.enabled = 0;
        return GPUDISP_OK;
    }
    if (!mode_valid(d, w, h)) return GPUDISP_ERR_MODE;
    reg_write(d, REG_ENABLE, 0);
    if (reg_read(d, REG_ENABLE) & 1U) return GPUDISP_ERR_DEVICE;
    blank(d, 1);
    d->info.enabled = 0;
    if (d->revision >= 2 && gpu_read32(d->mmio, 0x600) >= 8U)
        gpu_write32(d->mmio, 0x604, 0x1e1e1e1eU);
    reg_write(d, REG_BPP, 32);
    reg_write(d, REG_WIDTH, w);
    reg_write(d, REG_HEIGHT, h);
    reg_write(d, REG_BANK, 0);
    reg_write(d, REG_ENABLE, ENABLE_LFB);
    reg_write(d, REG_VWIDTH, w);
    reg_write(d, REG_XOFFSET, 0);
    reg_write(d, REG_YOFFSET, 0);
    blank(d, 0);
    if (!mode_matches(d, w, h)) {
        blank(d, 1);
        reg_write(d, REG_ENABLE, 0);
        return GPUDISP_ERR_MODE;
    }
    d->info.width = w;
    d->info.height = h;
    d->info.pitch = w * 4U;
    d->info.enabled = 1;
    return GPUDISP_OK;
}
static int provider_present(unsigned int index, const unsigned char *pixels,
        unsigned int stride, int x, int y, int w, int h, const unsigned int *palette) {
    if (index >= output_count || !pixels || !palette) return GPUDISP_ERR_ARGUMENT;
    struct GpuDevice *d = &devices[index];
    if (!d->info.enabled) return GPUDISP_ERR_DISABLED;
    if (stride < d->info.width || stride > ~0U / d->info.height) return GPUDISP_ERR_ARGUMENT;
    if (w <= 0 || h <= 0) return GPUDISP_OK;
    /* Wide sums avoid signed overflow even for adversarial dirty rectangles. */
    long long right = (long long)x + w, bottom = (long long)y + h;
    if (right <= 0 || bottom <= 0 || x >= (int)d->info.width || y >= (int)d->info.height)
        return GPUDISP_OK;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (right > d->info.width) right = d->info.width;
    if (bottom > d->info.height) bottom = d->info.height;
    for (unsigned int row = (unsigned int)y; row < (unsigned int)bottom; ++row) {
        const unsigned char *in = pixels + (GpuAddress)row * stride;
        for (unsigned int col = (unsigned int)x; col < (unsigned int)right; ++col)
            gpu_write32(d->framebuffer, row * d->info.pitch + col * 4U,
                        palette[in[col]] & 0x00ffffffU);
    }
    __asm__ volatile("" ::: "memory");
    return GPUDISP_OK;
}
static const struct GpuDisplayProvider provider = {
    GPUDISP_ABI_VERSION, sizeof(struct GpuDisplayProvider), provider_count,
    provider_info, provider_set_mode, provider_present, provider_refresh,
    provider_check_mode
};
const struct GpuDisplayProvider *gpu_ports_api(void) { return &provider; }
