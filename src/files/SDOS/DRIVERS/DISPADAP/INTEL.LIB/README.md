# Intel Internal Panel Adapter

Without optional host initialization, the original six-export ABI still presents
the BIOS/VBE framebuffer and only accepts its boot size. The build default is
640x480: a source framebuffer size, not the physical panel's native resolution.
Indexed SDOS pixels are converted to 32-bit RGB; terminal/panic output shares the
same framebuffer. This is not a 3D or general eDP modesetting driver.

The G510 report identifies Intel `8086:0416`, subsystem `17aa:3801`, DDI-A eDP,
and Samsung LTN156AT32L01 native timing:
`72330 kHz, 1366 1414 1446 1526, 768 770 775 790`.
See `hardware-reports/lenovo-g510/hdmi-report-20261114-163656`.

## Native Promotion

Optional exports in `panel.h`:

- `display_init(const struct IntelPanelHost *)` inspects the exact board and live
  firmware state. Callbacks, allocations and the module need kernel lifetime.
- `display_check_mode(int width, int height)` is cached and side-effect-free.
  It accepts the boot size and, only after validation, exactly 1366x768.
- `display_panel_info(struct IntelPanelInfo *)` takes caller-supplied `size` and
  returns versioned status, boot/current/native/source sizes and raw registers.

`display_set_mode` changes the source only when the firmware already runs the
exact native timing on a trained progressive DDI-A SST link. It never writes
panel timings, clocks, DDI, M/N, AUX, lane training, power or backlight registers.
The original boot source size remains selectable. No HDMI-style panel modes are
fabricated. The source/fitter fastset follows i915 `intel_update_pipe_config`.

Native scanout uses 1366 visible pixels and a 5504-byte aligned stride. Its eight
MiB reservation precedes HDMI's final eight MiB of the aperture. Contiguity and
all live plane ranges are checked before GGTT mapping. Backing and module stay
pinned until reboot, including after rollback; no unload API is provided.

Unknown routing/timing, non-linear/non-XRGB scanout, offsets, sprites/cursors,
FBC/PSR/IPS, overlap or mismatched boot metadata block promotion. Frame waits are
bounded and the live surface is checked. Failed restoration quarantines future
modesets without freeing DMA memory. Shared LP watermarks remain disabled after
resizing; HDMI stop does not restore stale enabled values while native is live.
Source size, stride, plane and fitter readback must also match before publishing
new BootVideo geometry, including after rollback. Quarantine never advertises a
confirmed native mode. These readbacks are not a physical visual-output test.

## Integration And Validation

The kernel initializes and pins the selected module during adapter setup and
uses cached capabilities for primary monitor mode validation. Explicit 1366x768
requests retain their exact width; unsupported requests fail without substituting
the boot size. GUIEDIT and Settings offer the native mode only when validated.
`GUIEDIT DEBUG` shows panel status and boot/source/native dimensions, and Settings
shows native availability or rejection status. Generic VBE remains fixed-mode.
Details: `research/intel-panel-resolution-2026-11-18.md`.
The follow-up `research/intel-panel-layout-2026-12-02.md` fixes the internal-only
layout rejection caused by an unchanged enabled-but-unplugged HDMI preference.
It does not add panel timings or relax hardware qualification.

Focused checks: `sh tests/intel_panel_test.sh`, `sh tests/intel_hdmi_test.sh`,
`sh tests/intel_primary_integration_test.sh`, `sh tests/monitors_test.sh`,
`python3 tests/intel_display_compile_test.py`.
They use simulated registers and isolated i686/x86_64 links, not a whole build.
This has not been tested on the physical Lenovo; QEMU does not emulate Haswell
eDP. Native/boot switching, terminal output and HDMI coexistence need hardware QA.

References: [Linux v4.9 display sequencing](https://github.com/torvalds/linux/blob/v4.9/drivers/gpu/drm/i915/intel_display.c),
[register definitions](https://github.com/torvalds/linux/blob/v4.9/drivers/gpu/drm/i915/i915_reg.h).
Register-reference license: `GPU/INTEL.LIB/licenses/i915-registers-MIT.txt`.
