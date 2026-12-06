#ifndef SDOS_WIFI_DRIVER_H
#define SDOS_WIFI_DRIVER_H
#include "user_api.h"

#define WIFI_DRIVER_ABI 3U
#define WIFI_CAP_DIAGNOSTICS 1U
#define WIFI_CAP_FIRMWARE_CHECK 2U
#define WIFI_CAP_SCAN 4U
#define WIFI_CAP_CONNECT 8U
#define WIFI_CAP_FIRMWARE_TEST 16U
#define WIFI_MAX_CORES 16U
#define WIFI_FIRMWARE_DIR "/SDOS/DRIVERS/WIFI/FIRMWARE/"

struct WifiCore { u32 id, revision, address, wrapper; };
struct WifiInfo {
    u32 size, capabilities, detected;
    u32 bus, slot, function, revision, subsystem;
    u32 bar, power_state, chip_id, chip_status, erom;
    u32 core_count, d11_revision, d11_reset, d11_ioctl;
    u32 nvm_status, nvm_revision;
    u8 mac[6];
    u8 reserved[2];
    struct WifiCore cores[WIFI_MAX_CORES];
    char stage[96];
    u32 cc_capabilities, otp_status, otp_layout, nvm_offset, nvm_source;
    u32 board_revision, board_flags, board_flags2;
    char country[3];
    u8 calibration[440];
};
struct WifiFirmwareInfo { u32 bytes, entries, lcn_offset, lcn_bytes, major, minor; };
struct WifiFirmwareTest {
    u32 verified_bytes, failed_offset, expected, actual;
    u32 reset, ioctl, restored;
    char stage[96];
};
struct WifiNetwork {
    u8 bssid[6], channel, security; /* security: 0 open, 1 privacy/WEP, 2 WPA, 3 RSN */
    u8 ssid_length;
    char ssid[33];
    u16 beacon_interval;
};
typedef u32 (*wifi_driver_api_fn)(void);
typedef int (*wifi_probe_fn)(struct WifiInfo* info, usize size);
typedef int (*wifi_firmware_fn)(const struct KernelApi* api, struct WifiFirmwareInfo* info);
typedef int (*wifi_firmware_test_fn)(const struct KernelApi* api, struct WifiFirmwareTest* test, usize size);

int wifi_erom_parse(const u32* data, usize words, struct WifiCore* cores, usize capacity);
int wifi_sprom_parse(const u8* data, usize length, u8 mac[6], u32* revision);
int wifi_firmware_parse(const u8* header, usize header_size, const u8* data, usize data_size,
                        struct WifiFirmwareInfo* info);
int wifi_parse_beacon(const void* frame, usize length, struct WifiNetwork* out);
u32 wifi_nvm_offset(u32 chip_status,u32 capabilities,u32 otp_status,u32 otp_layout);
int wifi_rx_ethernet(const void* frame,usize length,void* ethernet,usize capacity,usize* written);
#endif
