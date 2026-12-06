# MOUNT

`MOUNT DISKS`, `MOUNT PARTITIONS`, and `MOUNT VOLUMES` list registered hardware,
validated partition tables, and recognized filesystems. `MOUNT LIST` is the
volume listing. Addresses and capacities are in 512-byte logical sectors;
unknown capacities are explicitly reported, not guessed.

`MOUNT ADD 3 /mnt/disc` mounts volume ID 3. Omitting the path chooses a sanitized
label with `(2)`, `(3)`, etc. for collisions. Add `RO` for read-only operation.
`MOUNT REMOVE 3` unmounts it. These operations require the superadmin group;
system `/` and data `/data` cannot be replaced or unmounted. Mount points are
currently flat children of `/mnt`, not arbitrary paths over system/account
directories. Mount changes are not persisted across reboot.

`MOUNT RESCAN` discovers newly registered disks/previously absent media without
renumbering existing live records. Optional disk-module `disk_media` exports
refresh media presence and capacity. A detected media change invalidates the
old read-only external volume; unmount it and rescan to discover the new disc.
Rescan re-probes unmounted external volumes and assigns new IDs. Unmount before
changing media: a same-capacity replacement without an observed empty-drive
state cannot yet be distinguished automatically. FAT32 hot media replacement
is not supported; its live permission/cache state is deliberately retained.

Numeric IDs are stable for this boot. GPT partition GUIDs and MBR disk-signature
plus partition-number IDs are displayed for cross-boot identification. Cloned
disks may have identical UUIDs; numeric disk/volume IDs distinguish them.

The full kernel loads actual parsers from `/SDOS/DRIVERS/PARTITION/*.LIB` via the
versioned `partition_driver` export. Missing libraries do not remove the small
boot-selected MBR/FAT32 fallback. Booting directly from GPT is not added here.
GPT checks header/entry CRCs and usable ranges and can recover from a valid
backup when device capacity is known. 64-bit LBAs beyond the current 32-bit
disk I/O range are rejected, never truncated. MBR logical partitions have
bounded loop detection, container and overlap checks.

External read-only filesystems export `storage_fs_driver` from
`/SDOS/DRIVERS/FS/*.LIB`. Their contexts/libraries are kernel-owned. Auto-mounted
read-only media is readable by all accounts; an explicitly remounted external
volume belongs to its mounting account (superadmins can still read). FAT32
retains its existing per-volume ACLs. Hidden `__sdos_vol__` metadata is never
exposed through listing or direct API paths.

Current bounded registries: 16 disks, 256 partitions, 64 volumes (32 FAT32),
16 partition parser libraries and 16 external filesystem libraries. No command
formats, partitions, repairs, or writes a partition table.
