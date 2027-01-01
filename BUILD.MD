# Building SDOS

SDOS is compiled with its own compiler, **SDC** (`vendor/sdcutils`). So there are four steps:
build SDC, build SDOS with it, make a disk image, start it in QEMU.

The build runs on Linux. On Windows use WSL (Debian or Ubuntu); QEMU can then run in Windows.

## 1. What you need

```sh
sudo apt update
sudo apt install git python3 build-essential gcc-multilib nasm dosfstools mtools qemu-system-x86
```

gcc builds the SDC tools and the vendored libraries. gcc and NASM also take over the few files that SDC
cannot compile yet (see [below](#how-much-is-compiled-by-sdc)).

2 GB of free disk space is enough. The first build takes about 12 minutes on a laptop with a Ryzen 7 3750H,
later ones only compile what changed.

```sh
git clone https://github.com/SuperDiamondOS/SDOS.git sdos
cd sdos
```

On Windows, clone inside WSL (for example into `~/sdos`): it is much faster there than under `/mnt/c`,
and Git for Windows can change the line endings of the scripts.

## 2. Build SDC

```sh
./sdcutils_build.sh
```

This makes `dist/x86_64/sdcutils/linux/sdcc` (C), `sdcasm` (assembler) and `sdcrun`, which runs an SDOS
program on Linux. To compile and run its tests, too:

```sh
./sdcutils_build.sh test
```

`build.sh` in the next step does the same by itself when the tools are missing or old.

## 3. Build SDOS with SDC

```sh
ARCH=x86_64 ./build.sh
```

SDC is the default compiler. The finished system is in `dist/x86_64/filesystem`.

## 4. Make the disk image

```sh
ARCH=x86_64 ./package.sh --mbr-img
```

The image is `dist/x86_64/os.img`: a disk with a boot loader, a system partition and a data partition.
Both are 64 MB unless you say otherwise. With more room, and with SDFS (the file system of SDOS) for the data:

```sh
ARCH=x86_64 SDOS_FS_SIZE_MB=512 SDOS_DATA_SIZE_MB=128 SDOS_DATA_FS=sdfs ./package.sh --mbr-img
```

## 5. Start it in QEMU

```sh
ARCH=x86_64 ./qemu.sh
```

or, from a Windows command prompt with [QEMU for Windows](https://www.qemu.org/download/#windows):

```bat
set ARCH=x86_64
qemu.bat
```

The first start asks for a root password and a user. QEMU writes into `os.img`, so accounts and files are
still there next time; `package.sh` makes a new, empty one.

| Setting | Meaning |
|---|---|
| `./qemu.sh ide` | the image is an IDE disk instead of a USB stick |
| `ACCEL=kvm` | use the processor directly (Linux only), much faster |
| `RAM=2G` | memory, 4G if not given |
| `AUDIO=none` | no sound, for example when QEMU finds no sound output |
| `IMAGE=path` | start another image |

To use a real computer, write `os.img` to a USB stick (this erases the stick) and start from it with
a BIOS or a 64-bit UEFI (Secure Boot off): see [docs/build/hardware.html](docs/build/hardware.html).

To install SDOS on a disk inside a computer, make the installer with `ARCH=x86_64 ./package_installer.sh` and
write `dist/x86_64/installer.img` to the stick instead (`MEDIA_TYPE=iso` at the end makes `installer.iso`, for a CD too). It erases the disk or the partitions you choose there, and it has
been tested only in QEMU so far: see [docs/build/packaging.html](docs/build/packaging.html#installer).

## Other machines

| Machine | Build | Image | Start |
|---|---|---|---|
| 32-bit PC | `ARCH=i686 ./build.sh` | `ARCH=i686 ./package.sh --mbr-img` | `ARCH=i686 ./qemu.sh` |
| PC with a 64-bit UEFI | as above | the same `--mbr-img` | `BOOT_MODE=efi64 ./qemu.sh` (needs `ovmf`) |
| PC with a 32-bit UEFI | `ARCH=i686 ./build.sh` | `ARCH=i686 ./package.sh --efi-img` | `ARCH=i686 BOOT_MODE=efi ./qemu.sh` (needs `ovmf-ia32`) |
| ARM, QEMU `virt` | `ARCH=arm32 ./build.sh` | `ARCH=arm32 ./package.sh --virt-img` | `./qemu.sh virt` (needs `qemu-system-arm`) |
| Raspberry Pi 1 B+ | `ARCH=arm32 BOARD=rpi1b+ ./build.sh` | `ARCH=arm32 BOARD=rpi1b+ ./package.sh --rpi-img` | `./qemu.sh rpi1b+` |

`i686` is what you get without `ARCH`. The first ARM build downloads clang, lld and the ARM libraries
of your distribution with `apt-get download` into `build/toolchains`; nothing is installed.

## How much is compiled by SDC

Not everything yet. Each file goes to SDC first; if SDC cannot compile it, gcc or NASM (clang on ARM) does.
The build says at the end how many files that were, and `build/obj/<arch>/sdc-report.txt` names each one with the
reason. In December 2026 for x86_64, SDC compiled 253 of 295 C files and 147 of 150 assembler files.
Libraries from other projects, such as FFmpeg, are built with gcc by their own scripts.

```sh
SDC_STRICT=1 ARCH=x86_64 ./build.sh      # stop at the first file that SDC cannot compile
TOOLCHAIN=gnu ARCH=x86_64 ./build.sh     # gcc and NASM only: faster code, for comparing
TOOLCHAIN=gnu ARCH=x86_64 ./package.sh --mbr-img
ARCH=x86_64 IMAGE=build_gnu/dist/x86_64/os.img ./qemu.sh
```

The gcc build has its own folder, `build_gnu`, and does not touch the other one.

## Expansions

Python, Java, Linux programs and others are not in this repository; they are distributed separately. Put the folder of
an expansion into `src_expansions/` (make it if it is not there) and name it when you build:

```sh
ARCH=x86_64 EXPANSIONS=cpython ./build.sh
```

## If something goes wrong

- **`Permission denied`** for a script: the clone lost the executable bits. Use `sh build.sh`, or clone inside WSL.
- **`bits/libc-header-start.h: No such file`**: `gcc-multilib` is missing.
- **`mkfs.fat` or `mcopy` not found**: `dosfstools` or `mtools` is missing.
- **The image is too small** for what you added: give a larger `SDOS_FS_SIZE_MB`.
- **QEMU shows no window**: `QEMU_DISPLAY=sdl` or `QEMU_DISPLAY=curses` (text only).
- **Something looks stale**: delete `build/` and `dist/` and build again.

More: [docs/build](docs/build/index.html), and [docs/index.html](docs/index.html) for everything else.

## Before you rely on it

SDOS is a hobby system. It has users, file permissions and permissions for apps, and programs run in ring 3, but
**that does not hold a program that attacks it on purpose**: programs share one address space, and the kernel does
not check every pointer they pass to it. Do not run programs you do not trust on it, and do not keep secrets on it.
Details: [rings](docs/appdev/rings.html), [app users](docs/internals/appusers.html).

`remote_debug=` in `KERNEL.INI` gives whoever answers at that address the keyboard and the screen, without a password.
It is off. Turn it on only in your own network.
