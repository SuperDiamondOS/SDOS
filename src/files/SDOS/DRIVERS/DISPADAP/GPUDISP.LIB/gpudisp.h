#ifndef SDOS_GPUDISP_H
#define SDOS_GPUDISP_H

/* Native C ABI: i686 cdecl or x86_64 SysV, same architecture as the kernel. */
#define GPUDISP_ABI_VERSION 1U
#define GPUDISP_OK 0
#define GPUDISP_ERR_ARGUMENT (-1)
#define GPUDISP_ERR_DEVICE (-2)
#define GPUDISP_ERR_MODE (-3)
#define GPUDISP_ERR_DISABLED (-4)
#define GPUDISP_ERR_CAPACITY (-5)

#define GPUDISP_OUTPUT_VIRTUAL 1U
#define GPUDISP_OUTPUT_MODESET 2U
#define GPUDISP_OUTPUT_HOTPLUG 4U
#define GPUDISP_OUTPUT_FIXED_MODE 8U
#define GPUDISP_OUTPUT_UNAVAILABLE 16U

struct GpuDisplayOutput {
    unsigned int size;
    unsigned int key; /* stable provider-local connector identity */
    unsigned int flags;
    unsigned int connected;
    unsigned int enabled;
    unsigned int width;
    unsigned int height;
    unsigned int pitch; /* hardware framebuffer bytes per row, XRGB8888 */
    unsigned int max_width; /* driver limits; a mode must also fit framebuffer_bytes */
    unsigned int max_height;
    unsigned int framebuffer_bytes;
    unsigned int reserved;
    char name[32]; /* physical connector or explicitly labeled virtual output */
};

struct GpuDisplayProvider {
    unsigned int abi_version;
    unsigned int size;
    unsigned int (*count)(void);
    int (*info)(unsigned int index, struct GpuDisplayOutput *output);
    int (*set_mode)(unsigned int index, unsigned int width,
                    unsigned int height, int enabled);
    /* pixels points to the full output-local indexed-8 surface. stride is bytes.
       x/y/w/h describe an output-local dirty rectangle (clipped to the output).
       palette256 has 256 entries in 0x00RRGGBB; consumed synchronously, not kept.
       stride >= output.width; source covers (height-1)*stride + width bytes.
       For a span surface, pixels may point at this output's viewport origin. */
    int (*present)(unsigned int index, const unsigned char *pixels,
                   unsigned int stride, int x, int y, int w, int h,
                   const unsigned int *palette256);
    /* Refresh connection state. Existing keys remain stable across unplug/replug.
       Does not enable/modeset outputs or touch the primary display. */
    int (*refresh)(void);
    /* Optional, side-effect-free validation against cached limits after refresh.
       No PCI/MMIO access, even for an enabled output. Returns OK, ERR_ARGUMENT
       for an unknown index, or ERR_MODE. Success does not guarantee that a later
       hardware modeset will succeed. Check size and this pointer before use. */
    int (*check_mode)(unsigned int index, unsigned int width, unsigned int height);
};

/* info writes the entire v1 structure. Caller checks provider version/size first.
   Serial calls only; kernel must pin the library while retaining this table.
   set_mode(..., 0) ignores dimensions and disables only that output, retaining
   its last dimensions. Initially disabled outputs can have width/height/pitch 0.
   Invalid dimensions leave the previous mode unchanged. Hardware programming
   failure may leave that output disabled; re-query info after a failure.
   v1 supports width 320..max_width (multiple of 8), height 200..max_height. */
const struct GpuDisplayProvider *gpudisp_api(void);

/* All callbacks and provider images have kernel lifetime, not GUIEDIT's lifetime.
   list_library returns 1 for an entry, 0 at end, negative on filesystem error. */
struct GpuDisplayHost {
    unsigned int size;
    int (*list_library)(unsigned int index, char *name, unsigned int capacity);
    int (*open_library)(const char *path);
    void *(*get_export)(int handle, const char *name);
    int (*close_library)(int handle);
    unsigned int (*uptime_ms)(void);
    void *(*allocate)(unsigned int bytes);
    void (*release)(void *memory);
    unsigned int (*physical_address)(const void *memory);
};
int gpudisp_init(const struct GpuDisplayHost *host);
/* A GPU library exports gpu_ports_api and optionally gpu_ports_init(host).
   Rendering-only GPU libraries need not export either symbol. */
const struct GpuDisplayProvider *gpu_ports_api(void);

#endif
