#ifndef SDOS_DISK_DRIVER_H
#define SDOS_DISK_DRIVER_H
#include "disk.h"
#include "storage_reader.h"

#define DISK_DRIVER_ABI 1U
/* Optional disk_flush/host_flush result, never success: a completed command
   definitively rejected cache synchronization as unsupported. All other
   failures remain transport/media errors. Forward this value without bool
   normalization; the core returns 0 and records the unsupported capability.
   Filesystems may explicitly warn and continue with weaker durability. */
#define DISK_FLUSH_UNSUPPORTED (-95)
#define DISK_BUS_VIRTIO 1U
#define DISK_BUS_ATA 2U
#define DISK_BUS_USB 3U
#define DISK_BUS_BCM2835_SD 4U
#define DISK_BUS_ATAPI 5U
#define DISK_BUS_AHCI 6U
#define DISK_BUS_NVME 7U

struct DiskOps {
    disk_read_fn read;
    disk_write_fn write;
    disk_read_many_fn read_many;
    disk_write_many_fn write_many;
    void* context;
};
struct DiskBinding {
    u32 id, bus, location;
    struct DiskOps ops;
};
struct DiskDriver {
    u32 version, bus;
    const char* name;
    /* Called during boot, before tasks start. Never retains this stack record. */
    int (*attach)(const struct DiskBinding* device, struct DiskOps* out);
};
#define DISK_ENUM_MAX_CANDIDATES 32U
/* Optional .LIB export: int disk_hotplug(void). A driver with it can find new
   devices after boot: disk_enumerate is called again for every rescan. Returns 1
   when something was plugged in since the last enumeration. Only a quick look:
   it is asked whenever a program lists the disks. */
typedef int (*disk_hotplug_fn)(void);
int disk_hotplug_pending(void);
void disk_drivers_rescan(void);
struct UsbDeviceHost;
/* Kernel-only optional USB class-driver transport. A host and its callbacks
   must remain live/pinned for the kernel lifetime. Register before loading
   disk drivers; duplicate pointers are harmless. Returns 0 or a negative error. */
#define DISK_USB_HOST_MAX 8U
int disk_usb_host_bind(const struct UsbDeviceHost* host);
/* Optional USB disk-driver export. Called once per registered host, before
   attach/enumerate. Return 1 to accept, 0 to decline, negative on error. The driver retains
   accepted hosts (multiple calls must not erase previously accepted hosts).
   A driver exporting this is skipped when no host is accepted. */
typedef int (*disk_usb_bind_fn)(const struct UsbDeviceHost* host);
/* Optional .LIB export: disk_enumerate(index, out, media, name). Return 1 for
   a ready candidate, 0 for end, negative for an enumeration error. Indices are
   dense ordinals; location is the stable bus-specific physical identity.
   Set out->id=DISK_ID_INVALID and out->bus=driver->bus. Name is terminated
   within DISK_NAME_MAX. Kernel pins the library BEFORE the call. All ops,
   contexts and DMA storage stay library-owned for its pinned lifetime.
   Enumerated ops are ready; attach is only used to rebind bootstrap devices. */
typedef int (*disk_enumerate_fn)(u32 index,struct DiskBinding* out,
                               struct DiskMedia* media,char name[DISK_NAME_MAX]);
/* Optional .LIB export: int disk_media(u32 location, struct DiskMedia* out).
   The loader pins the export with its driver and uses it for explicit rescan. */
/* Optional .LIB export: int disk_flush(u32 location). See disk_flush_fn in
   disk.h. The loader pins and installs it after a successful attach/enumerate.
   Its absence means new transports have no flush/barrier support; only an
   explicitly certified wrapper may retain an existing pinned leaf callback.
   DiskOps deliberately remains ABI-stable. */
/* Optional pinned export: disk_wraps_transport(previous, replacement).
   Return exactly 1 only when replacement synchronously delegates every write
   to previous->ops, without write buffering or a new underlying transport.
   The loader may then retain the pinned leaf flush callback; the wrapper does
   NOT call disk_flush recursively. Absent/declined means normal replacement.
   Both arguments are temporary and must not be retained. */
typedef int (*disk_wraps_transport_fn)(const struct DiskBinding* previous,
                                      const struct DiskOps* replacement);

void disk_set_identity(u32 id, u32 bus, u32 location);
int disk_get_binding(u32 id, struct DiskBinding* out);
int disk_replace(u32 id, const struct DiskOps* ops, const char* driver);
/* Loader-only certified wrapper attachment. Reject stale bindings/generations;
   ordinary disk_replace always clears the old flush callback. */
int disk_replace_wrapped(const struct DiskBinding* previous, u32 generation,
                         const struct DiskOps* ops, const char* driver);
const char* disk_get_driver(u32 id);
void disk_drivers_load(void (*print)(const char*));
/* Whether this is an installer medium (INSTALLER=1 in KERNEL.INI). */
int disk_installer(void);
/* Before anything is mounted: the one driver the system disk needs, from the loader's memory. */
void disk_drivers_boot(const char* path,void (*print)(const char*));
/* Optional pinned rtsx_info export. Query must only copy cached state. */
typedef int (*disk_reader_info_fn)(u32 location,struct RtsxInfo* out);
int disk_set_reader_info(u32 id,disk_reader_info_fn info);
int disk_reader_info(struct StorageReaderRequest* request);
#endif
