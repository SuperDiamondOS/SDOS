# JPG.LIB

The existing six image API exports and `BrowserBitmap` layout are unchanged.
Callers need not change their ABI; `image_decode_scaled` accepts source photos
larger than its output bounds. Output uses SDOS's actual xterm color cube
(0, 95, 135, 175, 215, 255), plus its 24 grayscale entries, and opaque alpha.
It does not assume the incorrect uniform 51-step cube. EXIF orientation is
applied with aspect-fit scaling. This remains indexed color, not truecolor;
the VGA640 backend reduces it further to 16 physical colors.

The decoder uses the pinned `vendor/stb/stb_image.h` JPEG implementation only.
The dependency and license are declared in `vendorcfg.json`. Local upstream
changes are limited to freestanding header guards, a yield hook at each JPEG
block row and progressive IDCT row, and returning failure for an invalid marker
instead of accepting partial output. The wrapper validates JPEG segment lengths
and EOI, supplies bounded kernel allocation, and converts component planes
to bounded, scaled component storage rather than allocating full-resolution
RGB storage. Separable area filtering reduces aliasing when shrinking; centered
linear interpolation reconstructs subsampled chroma, including odd image edges.
Quantization happens after filtering. Full source component planes and IDCT
are still required: this is not a reduced-IDCT or streaming JPEG decoder.

Yield hooks use an 8 ms work-time budget when uptime_ms is available. The clock
is sampled again after yielding, so a long scheduler wait cannot trigger the
next yield by itself. Without a clock, every 16th checkpoint yields. Initial
entry still yields once, preserving reentry protection. Cancellation during
the actual synchronous decoder call is not implemented.

Return codes (existing success/signature conventions preserved):

- 0: decoded.
- -1: invalid API/output argument.
- -2: not a JPEG signature.
- -3: malformed/truncated JPEG or corrupt compressed data.
- -4: configured source/output/decoder-memory safety limit.
- -5: unsupported precision/coding/components (not ordinary progressive JPEG).
- -6: kernel allocation failure.
- -7: another decode is active in this shared library instance.

Source limits are 16384 pixels per axis and 64 Mi pixels. Decoder working
allocations are limited to 256 MiB; scaled output to 8 Mi pixels. Allocation
failure can occur below these limits on machines with less free memory. No
ICC color management or lossless/arithmetic/12-bit JPEG decoding is provided.

Tests live in `SDOS/GUI/APPS/MEDIAVIEW.BIN/tests` and include source-level
ASan/UBSan checks, allocation-failure injection and production ELF execution.
Dedicated quality/benchmark tests are in this unit's `tests` directory. Run
`quality.sh` from WSL/Linux with the repository's local camera sample; it
reports file-read wall time separately from resident-input decode CPU/wall
time and reconstructs the real display palette in PPM outputs. `compile.sh`
checks 32/64-bit x86 and both ARM32 targets without packaging anything.
`compare.py` compares those outputs with local FFmpeg area-filter references
in `research/media-jpeg`. These are host measurements, not guest I/O results.
