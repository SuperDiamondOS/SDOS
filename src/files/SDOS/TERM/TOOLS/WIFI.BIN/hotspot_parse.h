#ifndef SDOS_WIFI_HOTSPOT_PARSE_H
#define SDOS_WIFI_HOTSPOT_PARSE_H
#include "../../../LIBS/NET/WIFI.LIB/wifi_validation.h"
struct WifiHotspotCommand {
    u32 operation,timeout_seconds;
    struct WifiHotspotConfig config;
    char output[256];
};
/* Returns a constant, non-secret error message, or NULL on success.
   On failure the entire result is wiped; on success the caller must wipe it. */
const char* wifi_parse_hotspot(const char*,struct WifiHotspotCommand*);
#endif
