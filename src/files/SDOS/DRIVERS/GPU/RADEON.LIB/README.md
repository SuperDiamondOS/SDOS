# Radeon Hainan Off-Screen Backend

Target: Lenovo G510 Radeon HD 8570M, PCI 1002:6663. Intel remains the
display/scanout adapter. QEMU std VGA does not emulate this Radeon.

## Commands

`GPU INFO -o /gpu-info.txt` reads PCI and a small whitelist of direct MMIO
status registers. Normal driver discovery still uses PCI only.

`GPU DMA TEST -o /gpu-dma.txt` is an explicit, experimental hardware test.
It requires D0, an idle DMA engine, a BIOS-initialized VRAM aperture, and
disabled GPU VM context zero. It does not reset the GPU, load 3D firmware,
change Intel scanout, change clocks, or take over another GPU page table.

The test sizes BAR0 using the standard PCI mechanism, with memory decode
and bus mastering temporarily disabled, and restores both BAR halves and
the command register. It preserves 2 MiB at the end of visible VRAM in a
CPU backup. A 64 KiB ring, completion fence and off-screen surfaces all
reside inside that VRAM region. Commands never target system RAM.

The actual SI DMA engine performs a patterned fill, partial overwrite and
copy. Success requires the expected fence, consumed ring pointer and exact
pixel readback, not just PCI detection or an idle bit. Waiting is bounded.
On shutdown, original ring registers and VRAM contents are restored only
after the engine reports idle. An unconfirmed shutdown requires a reboot.
If a program ended without closing the card, `radeon_gl_open` takes the command
processor over once it has had no work for about 0.2 s; the tests below do not. All submitted GPU addresses
remain confined to VRAM, so no freed CPU allocation is used by the engine.

After a successful hardware test, try:

```
GPU OPENGL 2D RADEON
GPU OPENGL 3D RADEON
```

These now use a **real GCN compute shader** to render triangles, rather than
CPU rasterization plus GPU spans. The CPU submits Q16 vertices and colors;
the GPU performs viewport conversion, coverage, interpolation, depth
selection and pixel writes. CPU code reads completed VRAM back for window
composition, as requested. This is a small OpenGL-style API, not conformant
OpenGL, and uses programmable compute rasterization rather than the fixed
function graphics pipeline. Cube rotation remains application-side math.

Run `GPU SHADER TEST -o /gpu-shader.txt` first. The driver uploads the
unmodified AMD Hainan PFP/ME/CE firmware, initializes a polling CP ring,
uploads the native shader and checks clear pixels plus overlapping triangle
depth in both draw orders. No Radeon renderer is exposed unless this test
passes. If initialization fails, there is no silent CPU fallback. Omit the
backend argument to select Radeon on Hainan, software on other devices; use
`SOFTWARE` explicitly to retain the original CPU demo on the Lenovo.

`GPU USE RADEON` is still unavailable: that older global driver interface
operates directly on CPU framebuffers. This new VRAM backend is selected
per OpenGL demo, not globally, and does not accelerate every GUI window.

## OpenGL for programs

`radeon_gl_open`, `radeon_gl_raster`, `radeon_gl_copy` and `radeon_gl_close` (see
`radeon_gl.h`) give a program 120 of the 128 MiB of the card's memory that the processor
can see and run the shaders of `raster_shader.h`. LWJGL uses them; Minecraft 1.8.9 and 1.16.5
draw their worlds correctly with them on the Lenovo. At 650 MHz and 427x240 1.8.9 drew 60 to 72
pictures per second in a forest and 1.16.5 about 19.

`radeon_gl_begin` starts a run and returns at once; `radeon_gl_done` says whether it has
ended. LWJGL collects the next picture meanwhile and shows the one before it.

`driver_shutdown` stops both engines before a restart. It has not been tried with a
program still drawing.

## Engine clock

The card's BIOS starts it at 300 MHz. `GPU CLOCK 650` (or 400, 300) saves another speed in
`/SDOS/CONFIG/RADEON.INI`; `GPU CLOCK` alone shows the speed and the temperature. The setting
is used by `radeon_gl_open`, so for programs that draw with the card (Minecraft).

- Only these three speeds exist (`si_clock.c`). Their register values are those the card's own
  BIOS writes: its table SetEngineClock was run in a simulator, which gives exactly the
  registers the card has at 300 MHz. The BIOS also lists 750 MHz, but that needs a higher
  voltage; this driver never changes the voltage. 650 MHz runs at the 900 mV the card starts with.
- Nothing is written if the chip's leakage class, its voltage, memory speed or memory timings
  are not the ones these values belong to.
- The self-test is run at the new speed. If it fails, the card goes back to 300 MHz.
- `trying=1` is in the file during the change. If the computer froze, the next start finds that
  line and stays at 300 MHz until `GPU CLOCK` is used again.
- At 90 C, and when the program closes the card, it returns to 300 MHz. After a crash the next
  program that opens the card does that.
QEMU does not emulate Hainan and cannot prove the hardware backend works.
The renderer requires BIOS-initialized VRAM and leaves Intel scanout alone.
It does not reset the GPU, change its power state, or replace GPU page tables.
Failed shutdown requires a reboot; VRAM is restored only after confirmed idle.
CP firmware is not restored to its pre-test contents. The CP must be halted
and unowned before opening it. GPU virtual memory remains future work; no speedup is promised for other programs than those measured.

## References

- https://github.com/torvalds/linux/blob/v6.12/drivers/gpu/drm/radeon/ni_dma.c
- https://github.com/torvalds/linux/blob/v6.12/drivers/gpu/drm/radeon/si_dma.c
- https://github.com/torvalds/linux/blob/v6.12/drivers/gpu/drm/radeon/r600_dma.c
- https://github.com/torvalds/linux/blob/v6.12/drivers/gpu/drm/radeon/sid.h
- https://github.com/torvalds/linux/blob/v6.12/drivers/gpu/drm/radeon/si.c
- https://fuchsia.googlesource.com/third_party/mesa/+/refs/tags/gitlab/mesa-22.3.6/src/gallium/drivers/radeonsi/si_compute.c
- https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/amd/amdgpu/si_dma.c

The last reference confirms SI constant-fill packet size is in DWORDs,
while byte-copy packet size is in bytes. See REFERENCE-LICENSE.txt.

## Tests

`sh tests/radeon_test.sh` verifies packet encoding, 40-bit addresses, ring
wrap, timeout, readback corruption, shutdown and software/hybrid image
equivalence with a strict mock device under i686 and ASan/UBSan.

`sh tests/radeon_build.sh` builds just the affected modules. QEMU smoke
tests must verify hardware refusal on std VGA, software demos, mouse,
keyboard, window closing and both IDE/USB boot. Host tests additionally validate CP packets,
firmware byte order, register ABI, shader math, cache writeback, ring wrap,
and that hardware GL never modifies the CPU color/depth buffers before
readback. Host shader execution is explicitly a reference, not GPU proof.

`sh tests/radeon_shaders.sh` builds `shaders/triangles.cl` with isolated
LLVM 19 for `hainan` (GFX602). Its amdgpu_cs ABI uses s[0:3] for the output
buffer, s[4:7] for triangles, s[8:11] for dimensions/count/background,
s12/s13 for workgroup X/Y, and v0 for the local X lane. It uses 20 SGPRs,
23 VGPRs, no scratch/LDS. The generated header ships with the sources, so
normal builds need no LLVM. The script checks assembly round-trip bytes;
LLVM 19 does not support disassembling this generation.
