#ifndef SDOS_MONITOR_API_H
#define SDOS_MONITOR_API_H
#include "user_api.h"

#define MONITOR_MAX 8
#define MONITOR_COUNT 0U
#define MONITOR_INFO 1U
#define MONITOR_CONFIGURE 2U
#define MONITOR_REFRESH 3U
#define MONITOR_RESET 4U
#define MONITOR_DRIVER_INFO 5U
#define MONITOR_LAYOUT_GET 6U
#define MONITOR_LAYOUT_SET 7U
#define MONITOR_LAYOUT_STATUS 8U
#define MONITOR_CHECK_MODE 9U
#define MONITOR_CONFIG_ONCE 10U
#define MONITOR_POLL_INFO 11U
#define MONITOR_PRIMARY_INFO 12U
#define PRIMARY_CAP_MODESET 1U
#define PRIMARY_CAP_NATIVE 2U
#define PRIMARY_CAP_INTEL_PANEL 4U
#define MONITOR_POLL_BUDGET_MS 100U
#define MONITOR_PRIMARY 1U
#define MONITOR_FIXED_MODE 2U
#define MONITOR_HOTPLUG 4U
#define MONITOR_UNAVAILABLE 8U
#define MONITOR_MODE_FAILED 16U
#define MONITOR_ERR_INVALID -1
#define MONITOR_ERR_BUSY -2
#define MONITOR_ERR_UNAVAILABLE -3
#define MONITOR_ERR_LAST_DISPLAY -4

/* Physical resolutions and desktop coordinates are independent. LAYOUT_SET is
   atomic and queued to WM when running. STATUS: 1=pending, 0=applied, <0=failed.
   Mirror targets must be enabled, non-mirrored outputs (no cycles/chains).
   An unchanged enabled disconnected output may be carried as a dormant hotplug
   preference; it has no scanout/canvas extent and is not a usable last display.
   Changing/enabling an absent output still fails validation. CHECK_MODE queries
   only physical width/height support; placement bounds are enforced on apply. */
struct MonitorPlacement {
    u32 id,key;
    int enabled,x,y,width,height,mirror;
};
struct MonitorLayout {u32 count;struct MonitorPlacement outputs[MONITOR_MAX];};
/* Framebuffer pointers are never exposed through this API. */
struct MonitorInfo {
    u32 id, key, flags;
    int connected, enabled;
    int x, y, width, height;
    char name[48];
};
struct MonitorDriverInfo {
    u32 id, status, flags, width, height, pitch;
};
/* Cached primary capabilities/diagnostics; no hardware probing or pointers. */
struct MonitorPrimaryInfo {
    u32 flags,status,width,height,pitch,boot_width,boot_height;
    u32 native_width,native_height,source_width,source_height;
    u32 pipe,pipesrc,htotal,vtotal,fitter;
};
/* Read-only timing; no hardware access. A slow synchronous provider is not
   automatically retried. Explicit MONITOR_REFRESH probes once and rechecks. */
struct MonitorPollInfo {
    u32 samples, slow_samples, last_ms, max_ms, completed_ms, automatic_paused;
};
#endif
