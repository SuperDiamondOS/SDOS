SDVM 0.3 (x86_64 host, experimental 32-bit PC guest)
=================================================
Intel VT-x/EPT and AMD-V/SVM/nested paging backends are implemented.
Enable virtualization in firmware. SDVM does not change firmware policy.
There is no software CPU interpreter or fallback inside SDVM.

SDVM -info
SDVM -create /blank.img -size 16M
SDVM -demo
SDVM -demo -save /demo.img
SDVM -hda /guest.img -m 16 -timeout 30 -save /result.img
SDVM -cdrom /SDOS/PROGRAMS/SDVM/ISOS/SLAX32.ISO -m 512 -boot linux -timeout inf
SDVM -cdrom /SDOS/PROGRAMS/SDVM/ISOS/SLAX32.ISO -m 512 -timeout inf -display window
SDVM -hda /guest.img -m 64 -timeout 600 -display window
SDVM -cdrom /SDOS/PROGRAMS/SDVM/ISOS/SLAX32.ISO -m 256 -boot rescue -timeout inf

WINDOWS QEMU: use 10.2 or newer for nested AMD SVM. Windows QEMU 9.2
truncates descriptor/segment bases due to a 32-bit C long in its SVM helper.
SDVM now tests this before executing the guest and rejects broken emulation.
Debian's QEMU 10.0.8 is unaffected (Linux uses a 64-bit long).
This is not evidence that the ISO/flash drive is corrupt or AMD-V is absent.

-accel auto selects Intel or AMD; -accel vmx and -accel svm force one.
-boot linux loads /slax/boot/vmlinuz and initrfs.img from the supplied ISO,
then enters Linux's real-mode BIOS setup entry with normal live-system init,
text mode and VGA/PS2 console. It does NOT force rdinit=/bin/sh or timing hacks.
Use 512 MiB guest RAM for the full live system; nested emulation is slow.
-boot rescue explicitly requests the old diagnostic initramfs shell.
-append "kernel command line" replaces the Linux/rescue arguments.
-boot cd (the default) executes the BIOS El Torito no-emulation image.
ISOLINUX starts, but graphical menus/general live-CD support are incomplete.
For normal interactive Slax through ISOLINUX, press Esc to show the menu,
then Tab and append " text" before Enter. This keeps
the ISO's original kernel/initramfs and live filesystem. Login: root / toor.
The virtual PS/2 keyboard supports basic US text entry and arrow keys.
COM1 input is also supported when selected with a console=ttyS0,115200n8
kernel argument. -boot linux selects the VGA text-console path directly.
-hda executes sector zero of the actual raw disk image (including an MBR).
Its INT 13h services and PIO ATA READ/WRITE/IDENTIFY access only that RAM copy.
-display window (alias -gui) opens an SDOS-managed, movable window with an X.
It displays text, mode 13h, or a guest linear framebuffer, preserving aspect ratio.
Window mode exposes a Bochs-compatible PCI 1234:1111 display with 8 MiB VRAM,
32-bit XRGB pixels and DISPI ports. Linux's bochs DRM driver can use this for
Xorg's modesetting driver. VBE 2.0 linear modes are also available:
  0x140 = 640x480, 0x141 = 800x600, 0x142 = 1024x768 (all 32 bpp).
For Linux's vga= boot argument add 0x200, e.g. vga=0x340. Direct -boot linux
with -display window selects that mode; text boot without a window is unchanged.
VRAM is reserved from guest RAM and excluded from the BIOS usable-memory map.
In a guest shell, try modprobe bochs, then startx. The display is software
emulated, not 3D accelerated. The guest still needs its own Xorg packages/driver.
Guest mouse emulation and banked/planar SVGA modes are not provided yet.
Right Ctrl+Esc or X stops the VM and restores the previous host display mode.
Plain Esc (including Left Ctrl+Esc) goes to the guest's boot menu. It is NOT
a complete PC emulator. Omit -display window for text mode.

The demo executes 16-bit CPU instructions inside VT-x or SVM, uses INT 10h,
writes its boot sector to disk sector 2 via INT 13h, then halts. The -save
output is a raw disk image, NOT a VM RAM/CPU snapshot.

Input images must be raw, sector aligned, 512 bytes to 128 MiB, with a
55 AA boot signature. Guest RAM is 2..512 MiB. Images are loaded into RAM.
CD images are read-only regular ISO files, read on demand in 2048-byte sectors.
Guest writes never alter the input file; -save creates a separate file.
Existing output files are refused. No raw host disks/device passthrough.
Right Ctrl+Esc stops the guest. The default deadline is 10 seconds.
Use -timeout 1..3600 to set a deadline, or -timeout inf to disable it.
Unlimited runs still allow Right Ctrl+Esc and the window X to stop the guest;
host scheduling and the hardware execution-quantum limit remain active.
"guest stopped. VM exits" is an execution counter, not a CPU error code.
An interrupted/failed filesystem write may leave a partial output file.

This milestone has a small built-in BIOS, NOT SeaBIOS or EFI/OVMF:
- INT 10h teletype output, basic mode query.
- INT 13h CHS and EDD reads/writes, geometry and disk-size query.
- INT 12h memory size, INT 15h basic E820 map, INT 1Ah tick query.
- EPT/NPT maps only guest RAM; BIOS stub memory is read-only to the guest.
- All I/O and MSRs are trapped, not forwarded to real hardware.
- In PC mode, CPU exceptions are delivered to the guest. Unsupported VM
  exits, triple faults and nested-page violations stop with diagnostics.
- Virtual dual PICs, PIT, CMOS RTC, PS/2 keyboard, COM1 serial input/output,
  minimal PCI, PIO ATA disk, read-only ATAPI CD-ROM and basic VGA are provided.
- Failed ISO bulk reads retry in bounded 512-byte reads. Permanent errors
  include filename, byte offset, requested/returned lengths and API code.
  These happen in the host filesystem path, independently of Intel VT-x.
- HLT waits for virtual interrupts in PC mode, or stops the small demo.
- PIT, BIOS ticks and virtual TSC share an elapsed-time clock, including
  monitor work and guest HLT. Timer edges coalesce rather than accumulating.
- PIT count/status latches, atomic reloads, channel-2 gating and pending
  timer edges while IRQ0 is in service follow the virtual hardware state.
- Linux can use SDVM's KVM-compatible pvclock ABI on Intel and AMD. Its
  monotonic nanosecond clock does not count potentially coalesced PIT IRQs.
  Linux prints "KVM" for this compatibility interface; SDVM is still the
  monitor. Synchronous virtual I/O also advertises the no-I/O-delay feature.
  No unsupported KVM hypercalls/devices are advertised. The virtual
  wallclock epoch matches CMOS (2026-01-01), not the physical host's date.
- Intel VMX explicitly preserves guest CR2 across every exit. A timer/IO
  exit during Linux page-fault handling must not replace it with host CR2.
- The initial BIOS PIC unmasks IRQ0, IRQ1 and the cascade so boot menus
  can sleep waiting for timer interrupts instead of freezing their countdown.
- BIOS IRQ0 invokes INT 1Ch, including a bootloader's installed timer hook.

NOT implemented: full Slax desktop, EFI or 64-bit guests, APIC, full guest graphics,
network, sound, USB passthrough, general PC compatibility or VM snapshots.
This experimental ring-0 monitor is not a reviewed hostile-guest sandbox.

Staging the supplied ISO into x86_64 output only:
  ARCH=x86_64 ./build.sh
  sh tests/sdvm_stage_slax.sh
  ARCH=x86_64 SDOS_FS_SIZE_MB=512 ./package.sh --mbr-img
Keep SDOS_FS_SIZE_MB=512 when repackaging that filesystem afterwards.
Original ISOs and other architecture output trees are not changed.

QEMU TCG emulates AMD SVM for testing; nested CPU emulation is VERY slow.
For x86_64 + ACCEL=tcg, both launchers now default CPU to max unless overridden.
The older default QEMU CPU can expose SVM without nested paging; TCG alone
does not select a CPU with all required virtualization features.
ASIDs are address-space identifiers that tag cached address translations.
SDVM reserves ASID 0 for the host and uses ASID 1 for the guest; they are
not CPU cores. -info reports the exposed ASID count and SVM feature bits.
Windows cmd: set ARCH=x86_64, set CPU=max, set ACCEL=tcg, then qemu.bat ide
PowerShell: $env:ARCH="x86_64"; $env:CPU="max"; $env:ACCEL="tcg"; ./qemu.bat ide
WSL: ARCH=x86_64 CPU=max ACCEL=tcg ./qemu.sh ide
These are emulator tests, not evidence of physical acceleration speed.
WHPX/KVM availability alone does not guarantee nested virtualization support.

Host-side BIOS/parser tests, AMD SVM execution in QEMU and Intel VMX execution
in Bochs are separate from physical hardware tests. Both backends still
need physical validation. Save host work before testing on real hardware.
