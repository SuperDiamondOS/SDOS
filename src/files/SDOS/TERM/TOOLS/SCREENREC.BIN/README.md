# SCREENREC

## MP4 with sound

`SCREENREC -o /path/clip.mp4` records until `SCREENREC STOP`, Ctrl+Shift+R or the
red icon in the taskbar ends it. SCREENREC only checks the options (`--fps 5..60`,
`--quality small|normal|best`, `--scale 1|2`, `--seconds`, `--delay`, `--no-sound`,
`--overwrite`) and hands them to `/SDOS/GUI/APPS/RECORDER.BIN`; its README says more.

Everything below is about GIF files.

## GIF

Bounded, background desktop recording to GIF89a. This package uses the
`DESK_CAPTURE` operation implemented in the desktop compositor. Its shared ABI
is `src/files/SDOS/LIBS/KERNEL.LIB/screen_capture.h`. Older kernels report an
unavailable capture source and do not create an output file.

## Usage

Run from the graphical desktop terminal. The normal command starts a background
child and returns immediately; no `RUN` prefix is necessary. It never requests
keyboard capture, changes video modes, polls mouse input, opens a window, or
changes focus. Keep the desktop/terminal session open until it finishes.

```text
SCREENREC --help
SCREENREC -o /home/root/radeon2d.gif --delay 5 --seconds 15 --fps 10
GPU OPENGL 2D RADEON
SCREENREC -o /home/root/software2d.gif --delay 5 --seconds 15 --fps 10
GPU OPENGL 2D SOFTWARE
SCREENREC -o "/home/root/3d startup.gif" --delay 5 --seconds 20 --scale 2
GPU OPENGL 3D RADEON
```

Use a writable mounted destination with sufficient free space. Existing files
are refused via exclusive creation, including leaf links and directories.
Only `--overwrite` permits replacement. `--foreground` runs synchronously,
useful for diagnostics; the terminal's `RUN SCREENREC ... --foreground` is an
alternative background launcher. Duration is 1-120 seconds (default 10), FPS
is a maximum of 1-30 (default 10), initial delay is 0-30 seconds. Auto-stop is
the normal stop mechanism; forcibly killing the process can leave a partial
GIF. No input is consumed from the GPU demo.

`--width 640` preserves aspect ratio and never upscales. `--scale N` instead
divides each source dimension by N (1-16). The last width/scale option wins.
Output must fit 1280x1024; larger sources need downscaling. Output budget is
128 MiB by default, configurable with `--max-mib 1..1024`; the recorder stops
before starting a frame that would exceed the budget and appends the trailer.

## Format And Limits

- GIF89a, indexed color, no audio, one playback (not an endless loop). Local
  palettes preserve palette changes. Any ordinary GIF decoder can view it.
- Two output-sized indexed frames plus a 16 KiB append buffer; never the full
  recording in RAM. Maximum frame memory is 2,621,440 bytes, plus encoder and
  request state. Default 640x360 frame memory is 460,800 bytes.
- Literal LZW with regular clear codes favors simplicity, predictable memory
  and universal decoding over file size. Approximately 1.14 bytes per pixel
  per frame: 640x360 at 10 FPS is roughly 2.6 MB/s. Use smaller width/FPS on
  slow disks. Disk I/O and capture overhead affect the GPU demo's measured FPS.
- Actual inter-capture intervals are stored in centiseconds, carrying the
  sub-centisecond remainder. Missed sampling deadlines are skipped rather
  than replayed in a catch-up burst. GIF playback speed may be clamped by some
  viewers at very short delays. Blocking disk calls can delay completion.
- The source is the last completed composed virtual desktop, including its
  software cursor and extended-monitor layout; mirrored displays appear once.
  The media-wait overlay is selected while it is displayed. The current live
  monitor palette is copied as RGB888. Text mode and unmanaged graphics without
  an active compositor are unsupported. Resolution changes stop and finalize
  the clip. Capture never forces a compose or hardware/input poll.
- This is not physical scanout or HDMI capture. A glitch confined to scanout,
  hardware overlays/cursors, or a driver after logical composition may not
  appear. Nearest-neighbor downscale can hide single-pixel glitches. Use an
  external camera as well when diagnosing display-only artifacts.
- ENOSPC, read-only/permission and generic write failures stop immediately.
  Partial output is retained, not falsely reported complete. The last GIF
  frame may be incomplete on I/O failure; previous frames may be recoverable
  with ffmpeg. Never silently retries writes or truncates to repair a file.

## GPU FPS

Both `GPU OPENGL 2D` and `3D` show completed app FPS in their existing footer,
retaining RADEON GCN/SOFTWARE labels. It includes driver completion/readback,
copy and presentation cost, but does not count mouse-only repaints. It is not
the display refresh rate or pure shader throughput. The existing 33 ms frame
limiter is retained, so scheduler granularity can put the ceiling below 30 FPS
(typically 25 FPS for an otherwise instantaneous loop on a 10 ms clock).

The demo now uses monotonic uptime on x86 as well as ARM. Animation begins at
zero after device initialization; legacy RTC fallback waits for calibration.
Animation steps beyond 100 ms are clamped to avoid long-stall teleports, while
the FPS measurement still includes the full stall. This is a local timing
correction, not a Radeon performance fix.

## Focused Tests

`sh tests/screenrec_gpu_test.sh` runs host sanitizers and i686 tests, compiles
the two packages' C units for i686/x86_64 without a full build, links the
recorder objects to check freestanding dependencies, and verifies GIF decoding
with ffprobe/ffmpeg when installed. Outputs stay under
`research/screenrec-test-output/`; no physical disks or SD media are accessed.
`sh tests/screenrec_capture_test.sh` separately verifies the kernel capture
hook, current palette accessor and cached media-wait input guards, using
native sanitizers and i686 host tests.
