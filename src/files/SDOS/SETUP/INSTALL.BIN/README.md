# INSTALL: puts SDOS on a disk

`package_installer.sh` makes a medium that starts this program instead of EZBOOT. It asks for a
disk, wants the word `ERASE`, and then erases that disk. On a normal SDOS it can do nothing: the
kernel allows raw disk access only after a start with `INSTALLER=1` in `KERNEL.INI`.

The order matters: partition table gone, system volume, data volume, everything read back and
compared, and only then the new boot sector. An installation that was interrupted does not start.

All numbers are little-endian, 32 bits. CRC is the one of SDFS (`sdfs_crc32`).

| `/INSTALL/SYSTEM.PAK` | |
|---|---|
| head | `SDOSSYS1`, number of extents, first sector and sectors of the system volume, sectors in the extents, MiB the data volume needs, 512 bytes boot sector (code only), its CRC |
| each extent | first sector on the disk, sectors (at most 2048), CRC, the sectors |

| `/INSTALL/DATA.PAK` | |
|---|---|
| head | `SDOSDAT1`, number of records, KiB in all files |
| `1` folder | path |
| `2` file | path, number of pieces; each: size (at most 65536), CRC, bytes |
| `3` attribute | path, name, size, bytes |

A text is its length and its bytes. `src/build/installer_image.py` writes both files.
