#ifndef SDOS_WIFI_SELECTION_H
#define SDOS_WIFI_SELECTION_H
#include "management.h"
#include "wifi_session.h"
int wifi_parse_connect(const char*,struct WifiConnectRequest*,char*,usize);
int wifi_select_network(const struct WifiScanEntry*,u32,const struct WifiConnectRequest*);
#endif
