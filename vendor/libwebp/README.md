# SDOS libwebp Decoder Port

Pinned official stable release: **1.6.0**, tag commit
`4fa21912338357f89e4fd51cf2368325b59e9bd9`.

- Upstream: https://chromium.googlesource.com/webm/libwebp/+/refs/tags/v1.6.0
- Archive: https://storage.googleapis.com/downloads.webmproject.org/releases/webp/libwebp-1.6.0.tar.gz
- SHA-256: `e4ab7009bf0629fd11982d4c2aa83964cf244cffba7347ecd39019a9e38c4564`
- Official decoding API: https://developers.google.com/speed/webp/docs/api
- Local license, patent grant and attribution: `licenses/COPYING`, `licenses/PATENTS`, `licenses/AUTHORS`.

## Scope

`build/sources.txt` selects 26 portable decoder C translation units. The 54
upstream C/header files are unmodified; their hashes are in
`build/upstream.sha256`. The encoder, CLI, demux, incremental decoder, SIMD
implementations, and unrelated upstream files are not vendored. Some encoder
type declarations are necessary dependencies of shared upstream utility headers;
unused functions in those utility objects are discarded at link time.

The one local algorithm adaptation is `build/random.c`, derived and attributed
from upstream `src/utils/random_utils.c`. The decoder's sole initializer call
passes amplitude 1.0; the shim initializes the identical table and fixed-point
amplitude directly, eliminating a floating-point ABI. No image filtering or
pixel conversion algorithm is replaced. `build/freestanding.h` redirects this
initializer and allocation/memory primitives. All heap operations go through
the calling KernelApi, with a total transient allocation budget and cleanup.

`build/recipe.py` plugs into the existing vendor dispatcher without modifying
build-core files. It tracks all header dependencies, disables threads/SIMD on
every target, and links i686's compiler runtime for 64-bit integer division.
ARM uses the build system's usual compiler runtime. No host libc is linked.
The local `vendorcfg.json` and root `vendor.json` follow SDOS license conventions.

To reproduce the upstream import, download/extract the archive under `/tmp`,
then run `sh vendor/libwebp/build/import.sh /tmp/extraction-directory`. This
verifies the archive hash and imports the compiler-discovered header closure.
Run `sha256sum -c build/upstream.sha256` from this vendor directory to audit it.

## Image Contract

`WEBP.LIB` exports API version 1: `image_api`, `image_probe`, `image_decode`,
`image_decode_scaled`, and `image_destroy`, matching existing `image_lib.h`.
VP8 lossy, VP8L lossless, and still-image alpha are supported. Animated WebP
returns `-5`; this library neither plays animation nor claims that it does.

Output is the PNG/JPG-compatible indexed 6x6x6 color cube plus separate straight
alpha. Scaling is nearest-neighbor aspect-fit, never enlarges, and a zero bound
is unconstrained. Decode returns 0 on success; failure clears the output.
Call `image_destroy` with the same KernelApi. The destination must be empty
before decoding, as with the other image libraries.

Limits: 16 MiB compressed input, 4096 on each dimension, 4,194,304 source pixels,
64 MiB total transient allocations (including wrapper allocation headers and
the output planes at peak). RIFF extent must match the supplied input extent;
chunks, padding, reserved bits and extended canvas dimensions are checked.
Calls are serialized with a nonblocking guard because upstream DSP state and
allocator context are shared. Concurrent/reentrant decodes return `-7`.

Errors: `-1` invalid API/output arguments; `-2` invalid/truncated container;
`-3` corrupt bitstream; `-4` bounds/resource limit; `-5` animation unsupported;
`-6` allocator failure; `-7` busy.

## Verification

See `vendor/libwebp/tests/README.md` for isolated tests. No full OS build, installation or
packaging is needed. The completed checks cover x64/i686/ARM Cortex-A15/ARM1176,
no unresolved symbols, library size limits, ASan/UBSan, official-reference pixel
comparison, allocation failure, malformed input, and real viewer ELF loading.
See `research/webp-handoff.txt` for the frozen artifact path and integration run.
