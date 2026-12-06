/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef SDOS_RTSX_H
#define SDOS_RTSX_H
#include "disk_driver.h"
#include "../../USB/USBSTACK.LIB/usb_device_host.h"
#include "storage_reader.h"
int rtsx_info(u32 location, struct RtsxInfo* out);
int disk_usb_bind(const struct UsbDeviceHost* host);
const struct DiskDriver* disk_driver(void);
int disk_enumerate(u32 index, struct DiskBinding* out,
                   struct DiskMedia* media, char name[DISK_NAME_MAX]);
int disk_media(u32 location, struct DiskMedia* out);
int disk_media_state(u32 location,struct DiskMediaState* out,int rescan);
/* Loss detection only: 1 cached card ready/USB present, 0 absent, -1 unsafe.
 * Does not authorize required-volume recovery or detect idle card-only eject. */
int disk_media_present(u32 location);
#endif
