#ifndef SDOS_WIFI_CLIENT_H
#define SDOS_WIFI_CLIENT_H
#include "../../KERNEL.LIB/wifi_hotspot.h"
#include "../../KERNEL.LIB/wifi_vdev.h"
#include "../../KERNEL.LIB/wifi_router.h"
#define SDOS_WIFI_LIBRARY "/SDOS/LIBS/NET/WIFI.LIB"

/* Load exports with lib_get_export. Each call uses the supplied KernelApi;
   no process-local service or retained API pointer exists. Output buffers are
   required and capacity must cover the corresponding current ABI struct.
   Return 0 on success, otherwise the kernel error (or INVALID/UNSUPPORTED).
   Hotspot results must report the exact current struct size. Incompatible
   or missing successful payloads return WIFI_HOTSPOT_ABI_MISMATCH and are
   cleared. A mutating operation may already have taken effect before this
   response check. Rebuild library, CLI, kernel and driver together for v2.
   Request structs are borrowed; private copies are wiped before returning.
   Callers must wipe their own credentials and the successful OTP result.
   PASSWORD accepts the configured password plus an available single-use OTP;
   OTP_ONLY accepts only that OTP. OPEN has no encryption. MODE never silently
   creates a password: the kernel must reject PASSWORD when none is configured. */
int wifi_connect(const struct KernelApi*,const struct WifiConnectRequest*,struct WifiConnectionStatus*,usize);
int wifi_status(const struct KernelApi*,struct WifiConnectionStatus*,usize);
int wifi_disconnect(const struct KernelApi*,struct WifiConnectionStatus*,usize);
int wifi_scan(const struct KernelApi*,struct WifiNetworkList*,usize);
int wifi_hotspot_enable(const struct KernelApi*,const struct WifiHotspotConfig*,struct WifiHotspotStatus*,usize);
int wifi_hotspot_disable(const struct KernelApi*,struct WifiHotspotStatus*,usize);
int wifi_hotspot_status(const struct KernelApi*,struct WifiHotspotStatus*,usize);
int wifi_hotspot_setpasswd(const struct KernelApi*,const struct WifiHotspotPassword*,struct WifiHotspotStatus*,usize);
/* timeout_seconds=0 selects 300 seconds; otherwise 1..86400. */
int wifi_hotspot_otp(const struct KernelApi*,u32,struct WifiHotspotOtp*,usize);
int wifi_hotspot_mode(const struct KernelApi*,u32,struct WifiHotspotStatus*,usize);

/* Deliberately distinct from the driver ABI's wifi_connect/status/disconnect_fn. */
typedef int (*wifi_lib_connect_fn)(const struct KernelApi*,const struct WifiConnectRequest*,struct WifiConnectionStatus*,usize);
typedef int (*wifi_lib_status_fn)(const struct KernelApi*,struct WifiConnectionStatus*,usize);
typedef int (*wifi_lib_disconnect_fn)(const struct KernelApi*,struct WifiConnectionStatus*,usize);
typedef int (*wifi_lib_scan_fn)(const struct KernelApi*,struct WifiNetworkList*,usize);
typedef int (*wifi_lib_hotspot_enable_fn)(const struct KernelApi*,const struct WifiHotspotConfig*,struct WifiHotspotStatus*,usize);
typedef int (*wifi_lib_hotspot_disable_fn)(const struct KernelApi*,struct WifiHotspotStatus*,usize);
typedef int (*wifi_lib_hotspot_status_fn)(const struct KernelApi*,struct WifiHotspotStatus*,usize);
typedef int (*wifi_lib_hotspot_setpasswd_fn)(const struct KernelApi*,const struct WifiHotspotPassword*,struct WifiHotspotStatus*,usize);
typedef int (*wifi_lib_hotspot_otp_fn)(const struct KernelApi*,u32,struct WifiHotspotOtp*,usize);
typedef int (*wifi_lib_hotspot_mode_fn)(const struct KernelApi*,u32,struct WifiHotspotStatus*,usize);
int wifi_vdev_create(const struct KernelApi*,const struct WifiVirtualConfig*,struct WifiVirtualDevice*,usize);
int wifi_vdev_recv(const struct KernelApi*,u32,struct WifiVirtualPacket*,usize);
int wifi_vdev_send(const struct KernelApi*,const struct WifiVirtualPacket*);
int wifi_vdev_close(const struct KernelApi*,u32);
int wifi_vdev_status(const struct KernelApi*,u32,struct WifiVirtualDevice*,usize);
typedef int (*wifi_lib_vdev_create_fn)(const struct KernelApi*,const struct WifiVirtualConfig*,struct WifiVirtualDevice*,usize);
typedef int (*wifi_lib_vdev_recv_fn)(const struct KernelApi*,u32,struct WifiVirtualPacket*,usize);
typedef int (*wifi_lib_vdev_send_fn)(const struct KernelApi*,const struct WifiVirtualPacket*);
typedef int (*wifi_lib_vdev_close_fn)(const struct KernelApi*,u32);
typedef int (*wifi_lib_vdev_status_fn)(const struct KernelApi*,u32,struct WifiVirtualDevice*,usize);
int wifi_router_configure(const struct KernelApi*,const struct WifiRouterConfig*,struct WifiRouterStatus*,usize);
int wifi_router_status(const struct KernelApi*,struct WifiRouterStatus*,usize);
int wifi_router_start(const struct KernelApi*,const struct WifiHotspotConfig*,struct WifiRouterStatus*,usize);
int wifi_router_block(const struct KernelApi*,const u8[6],u32);
int wifi_router_reserve(const struct KernelApi*,const struct WifiRouterReservations*);
typedef int (*wifi_lib_router_configure_fn)(const struct KernelApi*,const struct WifiRouterConfig*,struct WifiRouterStatus*,usize);
typedef int (*wifi_lib_router_status_fn)(const struct KernelApi*,struct WifiRouterStatus*,usize);
typedef int (*wifi_lib_router_start_fn)(const struct KernelApi*,const struct WifiHotspotConfig*,struct WifiRouterStatus*,usize);
typedef int (*wifi_lib_router_block_fn)(const struct KernelApi*,const u8[6],u32);
typedef int (*wifi_lib_router_reserve_fn)(const struct KernelApi*,const struct WifiRouterReservations*);
int wifi_device_get(const struct KernelApi*,u32,struct WifiDeviceInfo*,usize);
int wifi_device_policy(const struct KernelApi*,const struct WifiDevicePolicy*);
int wifi_device_restore(const struct KernelApi*,const struct WifiDeviceUsage*);
typedef int (*wifi_lib_device_get_fn)(const struct KernelApi*,u32,struct WifiDeviceInfo*,usize);
typedef int (*wifi_lib_device_policy_fn)(const struct KernelApi*,const struct WifiDevicePolicy*);
typedef int (*wifi_lib_device_restore_fn)(const struct KernelApi*,const struct WifiDeviceUsage*);
#endif
