# Media Viewer

## Photo Performance And Color

The managed viewer requests the current image viewport dimensions instead of
always decoding to 1920x1080 and then nearest-neighbor shrinking again. JPEG
filtering and palette selection live in JPG.LIB; its public ABI is unchanged.
Movie conversion and transparent-image blending use the same actual xterm
palette levels. Neither path promises truecolor on an indexed or VGA16 display.

Loading distinguishes disk reads from decoding/filtering. After an image opens,
the status shows compressed KiB, accumulated filesystem-read milliseconds, and
decode/filter milliseconds (including scheduler yields), and total open time.
Read time excludes the explicit yields between 64 KiB reads. Read/decode
counters exclude library loading; total open time includes it. These counters
help distinguish disk latency from decode work rather
than assigning an entire slow open to the JPEG decoder. They require uptime_ms.
The synchronous decode yields cooperatively, but cannot yet be cancelled midway.

The focused test accepts `MV_MP4_LIB` to exercise a real MP4 ELF artifact while
keeping source-level ASan/UBSan coverage for the viewer/JPEG. If the local
`research/media-samples/SDTEST.MOV` exists, all its video frames and AAC metadata
are checked through the viewer. Audio playback is still unsupported.

Shared-architecture standalone WM client. Invoke:

```
/SDOS/GUI/APPS/MEDIAVIEW.BIN "/sd/photos/my photo.PNG"
```

Use the actual SDOS mount path for your card. The viewer only reads local files;
it does not fetch URLs, write media, retry failed reads, or change video modes.
It connects to the existing desktop service (starting WM when needed), owns a
managed window surface, and disconnects on close. Drag the title bar to move;
Escape/Q or the close button exits. Movies start automatically; Space or the
button pauses/resumes, and R replays. Playback is **video only, without audio**.

## Decoder support

- PNG uses `/SDOS/LIBS/MEDIA/IMAGE/PNG.LIB`, including alpha.
- JPG/JPEG uses `/SDOS/LIBS/MEDIA/IMAGE/JPG.LIB`. It supports 8-bit Huffman
  baseline/progressive JPEG, grayscale, RGB/YCbCr and Adobe CMYK/YCCK. EXIF
  orientation is applied, including files with separate EXIF and XMP APP1
  segments. The decoder uses component planes and builds only a scaled indexed
  output, not a second full-resolution RGB image. Source photos up to 64 MP
  and 16384 pixels per side are accepted within a 256 MiB decoder budget.
  Arithmetic-coded, lossless and 12-bit JPEG remain explicitly unsupported.
- WebP uses `/SDOS/LIBS/MEDIA/IMAGE/WEBP.LIB` through the same shared image API.
  The official-libwebp port decodes lossy VP8, lossless VP8L and still-image
  alpha. Animated WebP is explicitly unsupported. Real-library integration
  tests cover all three supported forms and malformed input. If the library
  is absent or incompatible, the viewer reports a missing decoder rather than
  a file I/O failure. See `research/media-viewer-handoff.txt` for the ABI contract.
- MOV/MP4 uses the existing `MP4.LIB` streaming index and real `H264.LIB` decoder.
  Supported videos have an avc1/avc3 H.264 track, constant frame timing, 8-bit
  YUV420 output, and dimensions at most 1920x1088. Main/High and reordered
  B-frames work. Ordinary QuickTime, fast-start files, AAC-containing files,
  extended-size metadata atoms, `co64` chunk tables and large `moov` blocks
  are tested. HEVC, ProRes, Motion JPEG, fragmented files, compact `stz2`
  tables and compressed `cmov` metadata remain explicitly unsupported.
  Track transforms and edit-list timing
  are not applied. Audio tracks are ignored and the window explicitly says so.

## Bounds And Failures

Images are read once in at most 64 KiB operations, capped at 16 MiB compressed
input; decoded image output is at most 1920x1080. That output bound does not
limit JPEG source dimensions to 1920x1080. PNG retains its existing source
limits. MOV/MP4 reads metadata and one
sample at a time, never the entire media payload: files below 4 GiB, metadata
at most 32 MiB, at most one million root boxes and as many samples, and at most 4 MiB
per compressed/converted sample. H.264 owns its bounded frame buffers. The
viewer copies each decoded frame into a dynamically allocated indexed bitmap.
No large media arrays are placed in the application BSS or stack.

Failed/short reads latch an I/O error and stop further reads; neither replay nor
the idle loop retries them. Invalid containers, unsupported codecs, missing
libraries, and viewer allocation failures have separate messages. JPEG now
distinguishes malformed/truncated data, unsupported coding, safety limits,
out-of-memory and a busy decoder. PNG still has a combined decoder failure.
All successfully acquired buffers/decoder handles are released on exit.

This experimental OS runs codecs in ring 0; bounded input handling is not a
security sandbox for hostile media.

## Focused Tests

From the repository root in the existing Linux/WSL toolchain:

```
sh src/files/SDOS/GUI/APPS/MEDIAVIEW.BIN/tests/run.sh
```

Tests generate local PNG/JPEG/WebP/MOV/MP4 fixtures using Pillow and FFmpeg,
compile/link only viewer objects for i686/x86_64, compile both ARM32 CPU targets
when local clang-19 exists, and use ASan/UBSan for the host harness and source
decoders. Alignment sanitization alone is disabled for the unchanged x86_64
ELF loader, which patches unaligned instruction immediates. H.264 is loaded
from the existing x86_64 SDOS ELF artifact (override
with `H264_LIB`); its prebuilt internals are not sanitizer-instrumented. There
are no mock codecs, dependency downloads, full builds, installs, or packaging.
The host WM adapter checks entry/lifetime/rendering, not real hardware graphics.
`MV_HOST_ONLY=1` reruns the host tests using already-generated fixtures.
Set `WEBP_LIB` to the real x86_64 port artifact to test lossy VP8, lossless VP8L,
alpha and malformed input through its exported ABI. The default is the existing
`build/dist/x86_64/SDOS/LIBS/MEDIA/IMAGE/WEBP.LIB`, when present; otherwise the
suite explicitly skips real WebP and checks the missing-library diagnostic.

`tests/elf.sh` runs both i686 and x86_64 production JPG/MP4/WebP/H264 artifacts
through the corresponding kernel ELF relocation/export loader. Build just these
packages before running it; it does not build/install/package the OS. The host
harness and source decoders are sanitizer-instrumented; loaded production
libraries are not. OOM injection and cleanup checks cover both paths.

When present, `research/media-samples/DSC_0001.JPG` is copied into temporary test
fixtures (never packaged). `MV_JPEG_SAMPLE` overrides that path. The supplied
6000x4000 EXIF-oriented photo is checked as a 720x1080 output, with a PPM preview
and Pillow reference in `build/tests/mediaview/fixtures`. Fixtures also cover
all eight EXIF transforms, progressive/CMYK/grayscale JPEG and distinct failure
messages. Generated MOV variants are first validated using native FFmpeg.

Static defaults are in `src/static_files/SDOS/CONFIG/ASSOC.INI`: both `gui.*`
and `text.*` entries for png, jpg, jpeg, webp, mov and mp4 launch this GUI app.
Existing per-user `~/.AppData/SDOS/settings/ASSOC.INI` overrides still win.
