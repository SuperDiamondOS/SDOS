#ifndef SDOS_INTEL_PANEL_H
#define SDOS_INTEL_PANEL_H

/* Optional primary-display extension. The kernel must pin this library and
   serialize init/check/info/set/present. No host callback may unload it. */
struct IntelPanelHost {
    unsigned size;
    unsigned (*uptime_ms)(void);
    void *(*allocate)(unsigned bytes);
    void (*release)(void *memory);
    unsigned (*physical_address)(const void *memory);
};
enum IntelPanelStatus {
    PANEL_BOOT_ONLY=0, PANEL_READY, PANEL_NATIVE, PANEL_WRONG_DEVICE,
    PANEL_BAD_BAR, PANEL_LINK_OFF, PANEL_UNKNOWN_TIMING, PANEL_UNSAFE_PLANE,
    PANEL_BOOT_MISMATCH, PANEL_LOW_POWER, PANEL_GGTT_CONFLICT,
    PANEL_NO_MEMORY, PANEL_FRAME_TIMEOUT, PANEL_QUARANTINED
};
#define INTEL_PANEL_INFO_VERSION 1U
#define INTEL_PANEL_CAN_NATIVE 1U
#define INTEL_PANEL_IS_NATIVE 2U
struct IntelPanelInfo {
    unsigned size,version,status,flags;
    unsigned boot_width,boot_height,width,height,pitch;
    unsigned native_width,native_height,source_width,source_height,pipe;
    unsigned ddi,transcoder,pipeconf,pipesrc,htotal,vtotal;
    unsigned plane,stride,surface,fitter;
};
int fb_init(const struct IntelPanelHost *host);
int fb_check_mode(int width,int height);
int fb_panel_info(struct IntelPanelInfo *info);
#endif
