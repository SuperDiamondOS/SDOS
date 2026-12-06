/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SDOS_WIFI_AMSDU_H
#define SDOS_WIFI_AMSDU_H
#include "wifi_driver.h"
int wifi_amsdu_validate(const u8*,usize);
int wifi_amsdu_next(const u8*,usize,usize*,u8*,usize);
#endif
