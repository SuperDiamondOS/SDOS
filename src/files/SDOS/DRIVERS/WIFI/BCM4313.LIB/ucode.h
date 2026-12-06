/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SDOS_BCM4313_UCODE_H
#define SDOS_BCM4313_UCODE_H
#include "wifi_driver.h"
struct WifiCoreIo {
    void* context;
    int (*map)(void*,u32);
    u32 (*read)(void*,u32);
    void (*write)(void*,u32,u32);
    void (*delay)(void*,u32);
};
int wifi_ucode_test(const struct WifiCoreIo* io,const struct WifiInfo* device,
                    const u8* microcode,usize bytes,struct WifiFirmwareTest* test);
#endif
