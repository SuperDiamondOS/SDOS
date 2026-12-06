#ifndef SDOS_SDFS_MOUNT_H
#define SDOS_SDFS_MOUNT_H
/* Full-kernel only. Zero means no experimental partition or a mounted /data.
 * Errors leave /data unavailable and stop boot before users/volume setup. */
int sdfs_mount_boot(void (*print)(const char*));
/* First I/O failure of the mounted boot data volume, or NULL. */
const char* sdfs_mount_io_error(void);
#endif
