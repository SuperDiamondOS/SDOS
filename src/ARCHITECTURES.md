# Shared Kernel Architectures

All three targets use `build.sh`, which invokes the single build engine in
`src/build/build.py`. `src/build/targets.json` selects toolchain flags, entry
points and kernel backends; it is not a separate build script per target.
Package discovery, hashing, compilation, linking and filesystem installation
are shared. `./build.sh --arch arm32 --plan` prints the selected source graph
without compiling or downloading tools.

The common kernel lives in `kernel/core/`. All architectures call
`kernel/core/boot/kernel_boot.c` to mount FAT32, read `KERNEL.INI` and launch
the startup application. Disk dispatch, FAT32, terminal and text-display
management are also shared. Platform initialization lives under
`kernel/arch_specific/`, with `x86/` for hardware code shared by i686 and
x86_64 and one directory per architecture for entry points and native ABIs.
The two x86 targets additionally share the allocator, kernel API, scheduler,
desktop, network/audio dispatch and boot services. ARM backends implement a
smaller API subset, not a separate filesystem or app source tree.

`kernel/arch_specific/x86_64/` contains the CPU-specific entry/IDT/TSS, ELF64 loader
and BOOT2 handoff adapter. It does not contain another shell, API table or
allocator. The shell and GUI are built from the normal `files/` packages.
Packages validated for both word sizes declare `SDOS_ARCHS="i686 x86_64"`
in their local `build.conf`. Unported vendor packages remain i686-only.

The browser, CURL, HTTP/TLS libraries and PNG/JPEG libraries are native on
both architectures. The GUI launcher includes `B: BROWSER`. Static files
and the generated CA trust store are installed for x64 too. BearSSL's native
cache is `build/vendor/bearssl/x86_64`; i686 never links those objects.
Native x64 now also builds MP4, H.264 (FFmpeg), AAC-LC (Helix), MP3,
HDA/SB16, WIFI/BCM4313, BATTERY/uACPI, QCA8172 Ethernet, SDPython and
the remaining terminal tools from those same package directories. These
vendor objects have separate x86_64 cache directories. Hardware driver
builds still require testing on their actual devices; QEMU is not a
substitute for validating BCM4313, QCA8172 or Radeon on the Lenovo.

```sh
ARCH=i686 ./build.sh
ARCH=i686 ./package.sh --mbr-img
ARCH=x86_64 ./build.sh
ARCH=x86_64 ./package.sh --mbr-img
```

Outputs stay separate in `dist/i686`, `dist/x86_64` and `dist/arm32/<board>`. In Windows CMD use
`set ARCH=x86_64` followed by `qemu.bat usb` or `qemu.bat ide`.
The x86_64 launcher defaults to HDA audio (callback mode); i686 keeps SB16.
`AUDIO_DEVICE=hda` or `AUDIO_DEVICE=sb16` overrides the emulated sound card.
SB16's small polled queue is not suitable for uninterrupted video playback.

BOOT2 passes native x64 USB driver files as data; long mode never calls its
32-bit disk functions. Native apps/libraries use ELF64 with relocations.
i686 flat apps and ELF32 libraries are not executable in long mode.

The shared scheduler uses a 100 Hz PIT interrupt on both x86 architectures.
Applications can be preempted without calling `api->yield()`. Each task has
its own interrupt/stack context and x87/MMX/SSE save area. Kernel API gates
defer timer preemption while shared kernel state is being changed; explicit
cooperative waits still work. Long kernel I/O calls are not forcibly
preempted, and this is a single-CPU scheduler, not SMP. Application libraries
are instantiated per task so mutable library globals are not shared by
unrelated applications. Kernel-owned driver instances remain persistent.
All code still runs in ring 0. Private app storage is not a secure userspace
boundary. The low BIOS handoff page remains mapped for shared VBE/RTC data.
Physical memory above 4 GiB, EFI64 and native x64 hibernation are not ready.
The native low-memory layout reserves 0x00900000..0x00940000 for ISA audio
DMA (SB16), below BOOT2 USB modules at 0x00A00000 and the heap at 0x02000000.
OHCI remains an unimplemented controller on i686 as well. The legacy
USBSTACK.LIB boot coordinator is replaced by the native BOOT2 handoff
adapter, not loaded as 32-bit executable code. ANALYZE remains a heuristic
instruction/API scan, not a complete x86 or x86_64 disassembler.

## Text Display Drivers

`/SDOS/DRIVERS/TEXTDISP/` contains executable libraries, separate from the
graphical DISPADAP drivers. `VGA.LIB` outputs x86 VGA text cells;
`FRAMEBUF.LIB` renders text into a supplied RGB boot framebuffer (the VBE
boot path). The current i686 EFI loader still selects legacy VGA text.
The shared terminal retains an early-boot fallback before FAT32 is mounted.
`TEXTDISP` lists drivers; `TEXTDISP USE VGA` or `TEXTDISP USE FRAMEBUF`
selects an available backend. The driver ABI lives beside its manager in
`kernel/core/textdisp/textdisp.h`.

Run `/SDOS/TERM/TEST/PREEMPT.BIN` to exercise two non-yielding workers and
verify their SIMD state survives context switches.

## ARM32 QEMU Bring-Up

```sh
ARCH=arm32 ./build.sh
ARCH=arm32 ./package.sh --virt-img
ARCH=arm32 ./qemu.sh
```

Windows CMD: `set ARCH=arm32`, then `qemu.bat`. PowerShell:
`$env:ARCH='arm32'; .\qemu.bat`. Requires `qemu-system-arm`.
The launcher uses QEMU `virt`, Cortex-A15, and 512 MiB RAM by default.
`RAM` overrides that default (minimum 128 MiB). Output appears in the actual
QEMU display window, not a serial console. Close the window to exit QEMU.

ARM uses the **same `src/files` app directories** as i686 and x86_64, selected
by `SDOS_ARCHS` in each package's `build.conf`. TERMINAL, FILES, TEXTEDIT, DD,
DISPLAY and TEXTDISP currently build for all three. There is no ARM-specific
terminal or monitor app. Adding ARM support to another portable package means
enabling `arm32` and implementing any missing kernel APIs, not copying its code.

The output chain is the shared terminal core, then
`TEXTDISP/DISPADAP.LIB`, then `DISPADAP/VIRTIO.LIB`, then QEMU's 640x480
32-bit virtio GPU scanout. The text driver draws dirty character cells through
the adapter's surface/present ABI; it does not access device registers.
`INPUT/VIRTIO.LIB` supplies keyboard and absolute tablet input from the same
QEMU window. It discovers each input device independently and retains pointer
button edges through complete event reports. The ARM launchers attach both.
These are executable ELF32 libraries loaded from FAT32, not text placeholders.
Native virtio-blk feeds the shared generic disk and FAT32 code. Virtio devices
and RAM are discovered through the board's device tree.

ARM apps and libraries use the shared ELF32 relocation loader. Apps receive the
same KernelApi layout. Each process has its own loaded image, library instances
and 256 KiB stack; the shared scheduler supports timer preemption and API yields.
Nested run calls wait for the child while other desktop apps keep running.
ARM virt networking uses a native VirtIO library and the shared network stack.
The same app sources build for ARM; x86 binary compatibility is not provided. There is
currently no MMU-based isolation; native ARM code is trusted kernel-mode code.
QEMU loads the boot ELF directly; `--virt-img` packages the FAT32 storage disk,
not an ARM MBR/EFI firmware boot image. PL011 remains optional source code,
disabled in the default build; no UART driver is preloaded by the launcher.

### Shared GUI Desktop

Run `GUI` on any architecture to start the same compositor and launcher.
ARM builds the shared GUI Terminal, Files, Clock, Snake, Settings and WinTest
packages, including Browser and Net. Missing apps appear disabled rather than
as placeholder programs. The current ARM scanout is fixed at 640x480 RGB;
unsupported resolution settings fall back to that real mode.

Windows have private double-buffered surfaces, focused keyboard input, draggable
title bars, close controls and a shared red-outline mouse cursor. Dirty regions
are composited through the display driver. The terminal runs the real terminal
process and commands with output captured into the window. `uptime_ms()` provides
a monotonic animation clock without app-specific BIOS memory accesses; Clock
uses the QEMU PL031 RTC on ARM. Both GUI and text fonts load from FAT32.

`TEXT` inside the GUI terminal requests a desktop-wide return to text mode.
The launcher waits while apps receive Escape and return through their normal
exit paths, then tears down surfaces and restores the original text shell.
The Text Mode launcher button follows the same path. This closes GUI windows;
it does not suspend them. A program that ignores Escape or is busy in I/O can
delay shutdown; the kernel does not forcibly destroy its active stack.

Regression checks: `sh tests/desktop_test.sh`, `tests/arm32_display.ps1 -Gui`,
and `tests/desktop_smoke.ps1 -Arch i686` / `-Arch x86_64`. QEMU tests use snapshots,
not a physical disk. Virtio input follows the
[OASIS Virtio 1.2 input-device protocol](https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html).

The ARM build reuses cached LLVM/LLD under `build/toolchains` and `/tmp`.
On first use it may download the Debian LLVM/LLD packages without installing
them system-wide. Generated ELF objects stay under `build/obj/arm32/<board>`;
cached modules stay in `build/dist/arm32/<board>`. All filesystem output is in
`dist/arm32/<board>/filesystem`. ARM package compilation uses SHA256 caching.

Bootloaders are organized by boot type: `bootldr/mbr/` is shared by both x86
targets; `bootldr/efi/i686/` holds the current IA32 EFI entry. ARM QEMU virt
loads its native entry directly. `bootldr/rpi1/` is the Pi ARMv6 firmware entry.
EFI64 remains unimplemented.

### ARM Board Selection

`ARCH=arm32 BOARD=virt` is the default. `ARCH=arm32 BOARD=rpi1b+ ./build.sh`
selects Raspberry Pi 1 Model B+ and compiles the same kernel and app source
tree for ARM1176. Package it with `ARCH=arm32 BOARD=rpi1b+ ./package.sh --rpi-img`.
The output is `dist/arm32/rpi1b+/os.img`, a microSD image with official Pi
firmware, a small ARMv6 loader and the separate `SDOS/KERNEL.ELF` on FAT32.

Board-specific memory maps, timers and entry code live in
`kernel/arch_specific/arm32/boards/`. Real BCM2835 SD, HDMI framebuffer and
PL011 input libraries live under the existing `files/SDOS/DRIVERS/` tree.
`SDOS_BOARDS` in a package's `build.conf` restricts hardware-specific drivers.
Application sources are not duplicated. Vendor caches are board-qualified,
so Cortex-A15 objects cannot enter a Pi build.

The Pi milestone uses DWC2.LIB plus USBHID.LIB for boot-protocol USB keyboards
and relative mice, with HDMI output and serial input disabled. Pi Ethernet,
audio and GPU acceleration drivers are not implemented yet. QEMU
uses `raspi1ap` (the same SoC, not an exact B+). Physical hardware testing is
still required. See `../research/arm32-boards.md` for commands and limitations.

Objects and cache signatures live under `build/obj/<arch>/`; completed
packages under `build/dist/<arch>/`; third-party caches under `build/vendor/`.
Filesystem installation merges the common `static_files/` tree with the
selected packages. It removes obsolete previously managed files, but keeps
user-added files such as media placed in `dist/<arch>/filesystem/`.
Persistent investigation notes belong in `research/`, not `build/`.
