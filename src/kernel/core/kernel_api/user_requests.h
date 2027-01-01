#ifndef SDOS_USER_REQUESTS_H
#define SDOS_USER_REQUESTS_H
/* What the generated API gates need to check addresses that ring 3 programs pass to the
   kernel. Part of kernel_api.c; generate_api_gates.py says which parameter needs what.

   The kernel may write everywhere, so it must not use such an address before it knows that
   the program itself may: ring3_user_range() and ring3_user_string() (ring3.c). What they
   have allowed stays the program's until the call ends, also when another thread frees it.

   Some requests lead to more addresses. They are used from a copy: another thread could put
   in different ones after the check. */
#ifndef SDOS_ARM32
#include "ring3.h"
#include "net_dispatch.h"
#include "transport.h"
#include "usb_api.h"
#include "storage_api.h"
#include "pty_api.h"
#include "desktop_api.h"
#include "screen_capture.h"
#include "sound_capture.h"
#include "wifi_session.h"
#include "wifi_hotspot.h"
#include "users_api.h"
#include "desktop.h"
#include "audio.h"

static usize user_times(usize a, usize b) { return a && b > ~(usize)0 / a ? ~(usize)0 : a * b; }

/* The bytes that kernel_api_video_blit_rect() reads. */
static int user_blit(const u8* pixels, int stride, int x, int y, int w, int h) {
    long long right = (long long)x + w, bottom = (long long)y + h;
    if (!pixels || stride <= 0 || w <= 0 || h <= 0) return 1;
    if (right > g_video_width) right = g_video_width;
    if (right > stride) right = stride;
    if (bottom > g_video_height) bottom = g_video_height;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= right || y >= bottom) return 1;
    usize first = (usize)y * (usize)stride + (usize)x, end = (usize)(bottom - 1) * (usize)stride + (usize)right;
    return ring3_user_range(pixels + first, end - first, RING3_READ);
}
static usize user_audio_bytes(usize frames) { return user_times(frames, kernel_api_audio_frame_bytes()); }

/* The request of wifi_control has no size of its own in the call: all but one begin with it. */
static int user_wifi_request(u32 operation, const void* request) {
    if (!request) return 1;
    if (operation == WIFI_CONTROL_CONNECT) return ring3_user_range(request, sizeof(struct WifiConnectRequest), RING3_READ);
    if (!ring3_user_range(request, sizeof(u32), RING3_READ)) return 0;
    u32 size = *(const u32*)request;
    return size <= sizeof(u32) || ring3_user_range(request, size < 65536U ? size : 65536U, RING3_READ);
}
static usize user_account_request(u32 operation) {
    switch (operation) {
    case USER_SETUP: return sizeof(struct UserSetupRequest);
    case USER_SETUP_BATCH: return sizeof(struct UserSetupBatch);
    case USER_RUN_AS: return sizeof(struct UserLaunchRequest);
    case USER_RUN_ON: return sizeof(struct UserLaunchOnRequest);
    case USER_SET_HOME: case USER_CREATE_SERVICE: return sizeof(struct UserHomeRequest);
    case USER_APP_MODE: return sizeof(struct UserAppModeRequest);
    case USER_PERMISSION_GET: case USER_PERMISSION_SET: return sizeof(struct UserPermissionRequest);
    default: return operation >= USER_APP_CREATE && operation <= USER_APP_RIGHTS ? sizeof(struct UserAppRequest) : sizeof(struct UserRequest);
    }
}

/* The gate has checked request itself (size bytes). A wrong size goes on as it is: the
   function refuses it before it looks at anything. */
static int user_net_transport(u32 operation, void* request, usize size) {
    struct NetTransportRequest r;
    if (!request || size != sizeof(r)) return g_kernel_api.net_transport(operation, request, size);
    r = *(struct NetTransportRequest*)request;
    if ((operation == NET_TCP_OPEN || operation == NET_TCP_START || operation == NET_UDP_SEND) && !ring3_user_string(r.host)) return NET_TRANSPORT_INVALID;
    if ((operation == NET_TCP_SEND || operation == NET_UDP_SEND) && !ring3_user_range(r.data, r.length, RING3_READ)) return NET_TRANSPORT_INVALID;
    if ((operation == NET_TCP_RECV || operation == NET_UDP_RECV || operation == NET_IPV6_TEXT) && !ring3_user_range(r.data, r.length, RING3_WRITE)) return NET_TRANSPORT_INVALID;
    int result = g_kernel_api.net_transport(operation, &r, size);
    *(struct NetTransportRequest*)request = r;
    return result;
}
static int user_pty_control(u32 operation, void* request, usize size) {
    struct PtyRequest r;
    if (!request || size != sizeof(r)) return g_kernel_api.pty_control(operation, request, size);
    r = *(struct PtyRequest*)request;
    if (operation == PTY_SPAWN && (!ring3_user_string(r.path) || !ring3_user_string(r.args))) return PTY_INVALID;
    if (operation == PTY_READ && !ring3_user_range(r.data, r.length, RING3_WRITE)) return PTY_INVALID;
    if (operation == PTY_WRITE && !ring3_user_range(r.data, r.length, RING3_READ)) return PTY_INVALID;
    int result = g_kernel_api.pty_control(operation, &r, size);
    *(struct PtyRequest*)request = r;
    return result;
}
static int user_usb_control(u32 operation, void* request, usize size) {
    if (request && operation == USB_OP_PORTS && size >= sizeof(struct UsbPortsRequest)) {
        struct UsbPortsRequest r = *(struct UsbPortsRequest*)request;
        if (!ring3_user_range(r.ports, user_times(r.max, sizeof(*r.ports)), RING3_WRITE)) return -1;
        return g_kernel_api.usb_control(operation, &r, sizeof(r));
    }
    if (request && operation == USB_OP_CONTROL && size >= sizeof(struct UsbControlRequest)) {
        struct UsbControlRequest r = *(struct UsbControlRequest*)request;
        if (!ring3_user_range(r.data, r.length, r.type & 0x80U ? RING3_WRITE : RING3_READ)) return -1;
        int result = g_kernel_api.usb_control(operation, &r, sizeof(r));
        *(struct UsbControlRequest*)request = r;
        return result;
    }
    if (request && operation == USB_OP_BULK && size >= sizeof(struct UsbBulkRequest)) {
        struct UsbBulkRequest r = *(struct UsbBulkRequest*)request;
        if (!ring3_user_range(r.data, r.length, r.endpoint & 0x80U ? RING3_WRITE : RING3_READ)) return -1;
        int result = g_kernel_api.usb_control(operation, &r, sizeof(r));
        *(struct UsbBulkRequest*)request = r;
        return result;
    }
    return g_kernel_api.usb_control(operation, request, size);
}
static int user_storage_control(u32 operation, void* request, usize size) {
    struct StorageRawRequest r;
    if (!request || (operation != STORAGE_DISK_READ && operation != STORAGE_DISK_WRITE) || size != sizeof(r))
        return g_kernel_api.storage_control(operation, request, size);
    r = *(struct StorageRawRequest*)request;
    if (r.count && !ring3_user_range(r.data, user_times(r.count, 512U), operation == STORAGE_DISK_READ ? RING3_WRITE : RING3_READ)) return STORAGE_INVALID;
    return g_kernel_api.storage_control(operation, &r, size);
}
static int user_desktop_control(u32 operation, void* data, usize size) {
    int result;
    if (data && operation == DESK_CAPTURE && size == sizeof(struct ScreenCapture)) {
        struct ScreenCapture r = *(struct ScreenCapture*)data;
        if (r.pixels && !ring3_user_range(r.pixels, r.capacity, RING3_WRITE)) return -2;
        result = g_kernel_api.desktop_control(operation, &r, size);
        *(struct ScreenCapture*)data = r;
        return result;
    }
    if (data && operation == DESK_SOUND && size == sizeof(struct SoundCapture)) {
        struct SoundCapture r = *(struct SoundCapture*)data;
        if (r.operation == SOUND_CAPTURE_READ && !ring3_user_range(r.samples, user_times(r.frames, 4U), RING3_WRITE)) return -2;
        result = g_kernel_api.desktop_control(operation, &r, size);
        *(struct SoundCapture*)data = r;
        return result;
    }
    if (data && operation == DESK_GLASS && size == sizeof(struct DeskGlass)) {
        struct DeskGlass r = *(struct DeskGlass*)data;
        long long rows = 0;
        for (u32 i = 0; i < r.count && i < MONITOR_MAX; i++)
            if (r.rects[i].h > 0 && (long long)r.rects[i].y + r.rects[i].h > rows) rows = (long long)r.rects[i].y + r.rects[i].h;
        if (r.count && (r.stride <= 0 || !ring3_user_range(r.background, user_times((usize)rows, (usize)r.stride), RING3_READ))) return -1;
        return g_kernel_api.desktop_control(operation, &r, size);
    }
    if (data && (operation == TRAY_POPUP || operation == TRAY_PIXELS) && size == sizeof(struct TrayPopup)) {
        struct TrayPopup r = *(struct TrayPopup*)data;
        if (r.width <= 0 || r.height <= 0 ||
            !ring3_user_range(r.pixels, user_times((usize)r.width, (usize)r.height), operation == TRAY_PIXELS ? RING3_WRITE : RING3_READ)) return -1;
        result = g_kernel_api.desktop_control(operation, &r, size);
        *(struct TrayPopup*)data = r;
        return result;
    }
    return g_kernel_api.desktop_control(operation, data, size);
}

#define RING3_CALL() ring3_user_call()
#define RING3_DONE() ring3_user_done()
#define RING3_ALLOWED(name, conditions) ((conditions) || (ring3_refused(name), 0))
#define RING3_REQUEST(name, operation, request, size) user_##name(operation, request, size)
#else
/* No rings on this processor. */
#define RING3_CALL() 0
#define RING3_DONE() ((void)0)
#define RING3_ALLOWED(name, conditions) 1
#define RING3_REQUEST(name, operation, request, size) g_kernel_api.name(operation, request, size)
#endif
#endif
