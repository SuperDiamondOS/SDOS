# SDOS

SDOS is a hobby operating system written from scratch: its own boot loader, kernel, drivers, desktop and
C compiler. It runs in QEMU and on real PCs, from a USB stick.

![The SDOS desktop with its start menu](docs/images/desktop.png)

## What it has

- **Three platforms** from one source tree: 64-bit PC (`x86_64`), 32-bit PC (`i686`) and ARM (`arm32`: QEMU `virt`
  and Raspberry Pi 1 B+).
- **A desktop** with windows, themes, several monitors, movable icons and a start menu. Files, Settings, a task
  manager, a media viewer and a web browser are included.
- **A terminal** with bash and many tools.
- **Users** with passwords, file permissions, and permissions for apps.
- **Preemptive multitasking** with processes and threads, and programs in ring 3.
- **Networking**: Ethernet, Wi-Fi, TLS, an HTTP client, SSH and FTP servers.
- **File systems**: FAT32, ISO 9660 and SDFS, its own.
- **Its own compiler**, SDC, which builds SDOS. SDC, TinyCC and NASM also run on SDOS itself.

How far each platform and driver is differs a lot; `x86_64` gets the most testing.

## Try it

On Linux, or in WSL on Windows:

```sh
sudo apt install git python3 build-essential gcc-multilib nasm dosfstools mtools qemu-system-x86
git clone https://github.com/SuperDiamondOS/SDOS.git sdos
cd sdos
ARCH=x86_64 ./build.sh
ARCH=x86_64 ./package.sh --mbr-img
ARCH=x86_64 ./qemu.sh
```

The first build takes about 12 minutes. [BUILD.MD](BUILD.MD) explains each step, the other platforms, and what to do
when something fails.

## Documentation

The documentation is a set of HTML pages in [`docs/`](docs/). Open `docs/index.html` from your clone in a browser:
writing apps, how the kernel works, drivers, building and testing, and a reference.

| Folder | What is in it |
|---|---|
| `src/kernel` | the kernel |
| `src/bootldr` | the boot loaders |
| `src/files` | programs, drivers and libraries |
| `src/build` | the build system |
| `vendor` | code from other projects, and SDC (`vendor/sdcutils`) |
| `tests`, `tools` | tests and helpers, such as remote debugging |

Expansions such as Python, Java and support for Linux programs are distributed separately.

## Security

**Do not rely on SDOS to protect anything.** It has users and permissions, but a program that attacks the system on
purpose can get around them. Do not run programs on it that you do not trust, and do not keep secrets on it.
What is open is listed in `docs/appdev/rings.html`.

Found a vulnerability? Please report it privately, as [SECURITY.md](SECURITY.md) says.

If you write the image to a USB stick or a disk, everything on that disk is erased. Try it in QEMU first.

## License

SDOS is free software under the [GNU General Public License v3.0](LICENSE).
Original repository: <https://github.com/SuperDiamondOS/SDOS>

The code from other projects in `vendor/` keeps its own licenses, which are in the folder of each project.
