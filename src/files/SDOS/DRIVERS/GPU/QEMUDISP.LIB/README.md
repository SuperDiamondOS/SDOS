# QEMUDISP: independent QEMU display outputs

Loadable KLIB v2 for i686 and native x86_64 only. The sole export is
`gpu_ports_api` (ordinal 1), returning the native ABI v1 table in `gpudisp.h`.
The existing DISPADAP primary remains display0 and is never claimed here.

## Supported hardware

- QEMU `secondary-vga`, PCI `1234:1111`, display-other class `0x0380`.
- One virtual output per enumerated PCI function, maximum 16 outputs.
- Assigned, non-overlapping BAR0 framebuffer and BAR2 MMIO below 4 GiB.
- 32-bit and low-address 64-bit memory BARs; no PCI resource allocation.
- DISPI at BAR2 + `0x500`, framebuffer size at DISPI register 10.
- Per-device attribute-controller blanking at BAR2 + `0x400`/`0x41a`, after
  selecting color-register decoding through BAR2 + `0x402`/`0x40c`.
- XRGB8888 scanout, converted synchronously from indexed8 plus palette.

All class `0x0300` VGA devices are skipped, even if several are present. There
is no access to global VGA/DISPI I/O ports (`0x3c0`, `0x1ce`, `0x1cf`, etc.).
PCI configuration uses `0xcf8/0xcfc` with local interrupts masked per transaction;
the caller must serialize provider access in SDOS's current single-CPU model.
Only the selected secondary's memory-decode command bit is enabled; no bus
mastering or IRQ enable is needed. BAR sizing restores both BARs and command,
and uses a 16-bit command write so PCI status W1C bits are not acknowledged.

Both current SDOS x86 kernels identity-map low 4 GiB, including typical QEMU
MMIO addresses such as `0xfebf0000`. No above-4-GiB mapping is assumed.

This is **not** a universal HDMI/DisplayPort driver. It does not implement
physical cable hotplug, EDID mode negotiation, PCI hotplug/removal, arbitrary
GPU connectors, acceleration, vblank synchronization, or atomic multi-head
commits. A different GPU needs its own device-specific provider implementation.
`connected` means the supported virtual adapter was successfully enumerated.

## Kernel integration

The unified builder discovers this library automatically for `i686 x86_64`,
excludes it on ARM, and adds all source-header parent directories to `-I`, so
kernel code can use `#include "gpudisp.h"` without a build-system change.

1. The DISPADAP/GPUDISP.LIB aggregator opens `/SDOS/DRIVERS/GPU/QEMUDISP.LIB`
   as owner0 and pins its handle.
2. Resolve `gpu_ports_api`, call it, validate version, size, and callback pointers.
3. Call `refresh()` once, then `count()` and `info()` for the registry.
4. If non-null, call `check_mode(index, width, height)` before accepting a mode
   configuration. Use `set_mode(index, 640, 480, 1)` for the initial enabled mode.
5. Call `present(index, surface, stride, x, y, w, h, palette256)` for dirty areas.
6. Use `set_mode(index, 0, 0, 0)` to blank/disable a secondary independently.

`refresh()` returns a status, not a count. Repeated calls preserve indices,
modes, and keys without touching hardware again. `GPUDISP_ERR_CAPACITY` leaves
the first 16 outputs usable. Keys encode `(bus << 16) | (slot << 8) | function`,
not the compact PCI config BDF format. Output names are `QEMU-bb:ss.f`.

New disabled outputs report zero mode dimensions until enabled. Disabling
retains the last dimensions. Supported modes have width 320..4096 in multiples
of 8 and height 200..2048, and must fit actual VRAM and BAR0 capacity. Register
readback can reject a mode on older implementations. Invalid arguments do not
change an active mode; a hardware programming failure can leave it disabled.
Re-query `info()` after failure. `max_width`/`max_height` are independent driver
limits, not a promise their product fits VRAM. Enabling clears visible VRAM.

`check_mode` is an optional callback appended after `refresh`; the ABI version
remains 1, with the enlarged provider size (32 bytes on i686, 56 on x86_64).
It uses only cached state and does not read/write hardware or alter an active
mode. It returns `GPUDISP_OK`, `GPUDISP_ERR_ARGUMENT` for an unknown index, or
`GPUDISP_ERR_MODE` for dimensions/alignment/VRAM rejection. Call `refresh` first;
validation before enumeration reports an unknown index. Passing validation is
not a guarantee against later modeset hardware failure. Callers validate the
new table size, and check the callback pointer before invoking it.

The source passed to `present` is the full output-local indexed8 surface,
not a dirty-rectangle subpointer. Stride is bytes and must be at least the
output width. The source spans at least
`(output.height - 1) * stride + output.width` bytes. For a spanning desktop,
the pointer may be anchored at this output's viewport origin while the stride
remains the full desktop stride.
Dirty coordinates are output-local and clipped without signed overflow.
Palette entries are `0x00RRGGBB`; the high byte is ignored. Palette changes
require repainting affected pixels. Pointers are consumed before return.

## Tests

From the repository root in Linux/WSL:

```sh
sh tests/gpudisp_test.sh
sh tests/gpudisp_qemu_test.sh
```

Use `sh tests/gpudisp_test.sh --unit-only` for 32/64-bit mock tests and sanitizers
without rebuilding native driver libraries or running loader tests.

The first suite runs 32/64-bit mock tests, ASan/UBSan, both native ELF links,
and the existing SDOS loaders against the provider's relocated function table.
Artifacts stay under `build/tests/gpudisp` and no kernel files are modified.
The second uses a stopped QEMU with one real VGA and two real secondary-vga
device models. Only the transport is substituted with qtest; it runs the same
production enumeration, modeset, and present code. QMP screendumps verify real
rendered scanout pixels/resolutions and per-output blanking. It is not a full
SDOS registry/compositor boot test. Test-only PCI assignments replace firmware
resource setup because the CPU is stopped. It never uses host PCI hardware.

Example VM graphics arguments (keep the normal SDOS boot/disk arguments):

```sh
-vga std -device secondary-vga,id=extra0 -device secondary-vga,id=extra1
```

QEMU display-console selection is frontend-specific; each device has its own
console. Do not use extra `-device VGA` instances as a substitute here.

## Primary references

- https://www.qemu.org/docs/master/specs/standard-vga.html
- https://github.com/qemu/qemu/blob/master/hw/display/vga-pci.c
- https://github.com/qemu/qemu/blob/master/hw/display/vga.c
- https://github.com/qemu/qemu/blob/master/include/hw/display/bochs-vbe.h
