# Lenovo G510 Haswell HDMI

Native connector backend for Intel `8086:0416`, Lenovo subsystem `17aa:3801`.
Hardware report `hardware-reports/lenovo-g510/hdmi-report-20261114-163656`
confirms internal eDP on DDI A and external HDMI on DDI B. This is separate
from DISPADAP/INTEL.LIB, which supplies the primary boot framebuffer and optional
validated native-panel source promotion. The panel is not a second GPU output.

The driver polls DDI-B DDC/EDID, validates checksums, and debounces disconnects.
Refresh transfers at most one 128-byte block: base EDID first, CTA on the next
refresh. Valid CTA modes remain cached until base EDID changes or disconnect is
confirmed. A sink with an extension becomes connected only after the staged
block passes checksum validation, so restoring a saved CTA-only HDMI mode cannot
race incomplete capabilities. Extension failures restart validation on the next
poll; a sink without extensions is ready after one base read. Original 50 ms
transfer and 20 ms STOP timeout tolerance is retained for clock-stretching sinks.
Normal one-block reads take about 12 ms; genuinely slow/faulting buses still trip
the monitor poller's 20 ms circuit breaker and manual refresh can retry. There
is no provider API change or added poll timer.
One-time provider initialization completes both initial blocks before saved
layouts are loaded, preventing a plugged-in saved HDMI output from being disabled
as temporarily disconnected. This setup can take about 24 ms; it is not repeated
by mode queries or automatic polling.
It programs a free Haswell pipe and WRPLL, maps a private kernel-owned 8 MiB
scanout into the GGTT aperture, and outputs RGB over HDMI using DVI-compatible
TMDS. No HDMI audio, HDCP, or DisplayPort link training is implemented.
Supported progressive timings: 640x480, 800x600, 1024x768, 1280x720, 1920x1080
at approximately 60 Hz, only if advertised by the attached monitor. The default
is 640x480; the Dell's 2560x1440 preferred mode is not yet implemented.

Safety boundaries:
- Exact board/device allowlist. Unrelated Intel/Radeon hardware is untouched.
- No BIOS bridge and no global VGA mode changes.
- Never steals an active firmware HDMI link, panel pipe, or shared PLL.
- Rejects overlapping firmware scanout buffers and active sprite/cursor planes
  before reserving the final 8 MiB of the aperture. DISPADAP/INTEL owns the
  preceding 8 MiB for native panel scanout; a future render driver must honor both.
- Does not restore stale enabled shared low-power watermarks when the panel has
  moved to its native reservation while HDMI was active. Other saved state still
  restores normally; panel link, timing and plane registers are never written.
- Saves/restores touched registers and GGTT PTEs. On a stop timeout the backing
  memory remains pinned and the driver refuses further modesets.
- Per-output failure does not take down the primary desktop.

`GUIEDIT REFRESH`, `GUIEDIT DEBUG`, then `GUI` exercise the driver. If firmware
already owns HDMI (status 4), boot without HDMI attached, then plug it in. The
native sequence is covered by simulated-register tests, but physical operation
still requires testing on the Lenovo. QEMU does not emulate Haswell DDI hardware.

References: Intel Haswell PRM Volume 11a Display (2013), HDMI/DVI sequence
pp.175-177; Linux v4.9 i915 register definitions and display/DDC sequencing.
Register-reference license is included under `licenses/`.
