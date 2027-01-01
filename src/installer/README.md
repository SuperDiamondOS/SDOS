# The SDOS installer

`package_installer.sh` makes a medium that puts SDOS on a disk. The medium is a small SDOS of its
own, without a data volume (`NO_DATA=1`). This folder says what it is made of:

| | |
|---|---|
| `keep_list.txt` | the files and folders of SDOS that the medium needs |
| `static_files/` | files on top of that, such as the `KERNEL.INI` that starts `LDR.BIN` |
| `src/SDOS/INSTALLER/` | the programs: `LDR.BIN` asks which installer to start, `GUI.BIN` is the graphical one, `CLI.BIN` the one in text mode |
| `src/SDOS/GUI/CORE/WM.BIN` | the window manager of the medium: only the installer, the same picture on every screen that has a driver |
| `src/engine/` | what every installer does, without a screen |

A change of `keep_list.txt` or `static_files` needs only `package_installer.sh`; a change of `src`
needs `build.sh` first. The packaging adds `SYSTEM.PAK` and `DATA.PAK`. `MEDIA_TYPE=iso` puts the same
medium into an image for CDs (`src/build/iso_image.py`).

## What an installation does

The whole medium is read and checked before it asks for a disk. Then, in this order:

1. with a new partition table, everything before the first partition becomes zero, and the MiB behind the
   last one; without, the changed table is written and the first MiB of SDOS_SYS and SDOS_DATA becomes zero
2. SDOS_SYS (FAT32) with the boot loader and SDOS_DATA (SDFS, or FAT32 if that is wanted) are written
3. all of that is read again and compared
4. the first sector of SDOS_SYS, then the partition table and the boot sector of the disk
5. the entry in the menu of GRUB, if GRUB starts SDOS

So an installation that was interrupted does not start. `engine/layout.c` keeps the partitions in
memory until step 4 and uses the same code as the kernel (`partition_table.h`). `engine/fat_volume.c` writes SDOS_SYS in
one go: it knows all files beforehand (`tests/fat_volume_test.py` tests it without SDOS). Writing to
disks needs a kernel that was started with `INSTALLER=1`.

SDOS_DATA can have a journal, compression and encryption (`struct InstallData`). Encryption writes
the whole partition once, and its keys need a processor with RDRAND, as in SDOS itself.

Moving a partition or changing its size does not wait for that order: `layout_place` asks the kernel
(`STORAGE_PARTITION_PLACE`), which does it at once with the volume in it. The code is
`src/kernel/core/disk/partition_place.h` for FAT32 and `src/kernel/core/sdfs/sdfs_size.h` for SDFS, and
`DISKCLI` and the Disk Manager use the same. Everything is checked before the first write, but after that a
power cut can destroy the volume. Tests: `tests/partition_place_test.py` (without SDOS, with power cuts)
and `tests/automated/test_partitions.py`.

## What starts SDOS

BOOT2 is in the reserved sectors of SDOS_SYS, from sector 32 of the partition on, so nothing but the
446 bytes of the boot sector is outside the partition. There are two boot sectors from the same source
(`src/bootldr/mbr/mbr_boot_rec.asm`), and both know the place of BOOT2:

| | |
|---|---|
| `MBR.BIN` | for the first sector of a disk, MBR or GPT |
| `BOOTLDR.BIN` | for the first sector of SDOS_SYS; a copy is the file `/SDOS/BOOTLDR.BIN`, which GRUB can chainload |

A UEFI starts `/EFI/BOOT/BOOTX64.EFI`: with a GPT, SDOS_SYS is the EFI system partition. The GPT also
has the boot sector for BIOS, so the same disk starts both ways.

If a GRUB starts SDOS, the first sector of the disk stays as it is. `engine/grub.c` finds the menu of
GRUB on ext2, ext3 and ext4. It replaces the comment at the beginning of `/etc/grub.d/40_custom` (the
standard one of GRUB), and its copy in `grub.cfg`, with an entry of exactly the same length: two or
three sectors change, and neither a size nor the journal. Where that is not possible, nothing is
written and `/SDOS/BOOT/GRUB.TXT` has the lines to add in Linux.

Tests: `tests/installer_grub_test.py` (volumes made by mke2fs) and `tests/automated/test_grub.py`
(a real GRUB).

## PAK files

One volume: a list of all its folders and files with their attributes, times, properties and
contents, similar to a WIM. `SYSTEM.PAK` and `DATA.PAK` have the same format, whatever filesystem
they will get. Rights and links of SDOS are files too (`__sdos_vol__`).

    python3 src/build/pak.py list SYSTEM.PAK
    python3 src/build/pak.py check SYSTEM.PAK
    python3 src/build/pak.py extract SYSTEM.PAK NEW_FOLDER

All numbers are little-endian. A CRC is the CRC-32 of zlib and has 4 bytes.

| Head, 64 bytes | |
|---|---|
| 8 | `SDOSPAK1` |
| 4 × 4 | version (1), number of entries, of folders, of files |
| 8 | bytes in all files |
| 16 | name of the volume, filled with zeros |
| 12 | zeros |
| 4 | CRC of the 60 bytes before |

| Entry | |
|---|---|
| 4 | size of the following, without its CRC; at most 65536 |
| 1, 1 | kind: 1 folder, 2 file, 0 the end (and nothing after it but the CRC); zero |
| 2 | number of properties |
| 4 | attributes as on FAT: 1 read-only, 2 hidden, 4 system, 16 folder, 32 archive |
| 3 × 8 | created, modified, accessed: year (2), month, day, hour, minute, second, hundredths; year 0: not known |
| 8 | size of the file |
| 2, n | length of the path, path in UTF-8 without `/` at the beginning |
| each property | length of the name (2), size of the value (4), name, value: the attributes of SDFS |
| 4 | CRC |

Folders come before what is in them, and files after all folders. The contents follow the entry of
a file in pieces until its size is reached: size (4, at most 65536), CRC of the contents, contents.
If the highest bit of the size is set, the piece is only zeros and they are not stored.
