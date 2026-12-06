# H264.LIB

This relocatable ELF library uses FFmpeg's single-threaded software H.264
decoder. It supports 8-bit YUV420 Baseline/CAVLC, Main/CABAC and High profile,
including B-frame reordering, at sizes up to 1920x1088. It is not GPU decoding.

`media_api()` returns 3. `h264_decoder_decode()` accepts one Annex-B access unit
per call. A return of 0 produces a frame; 1 means more input is needed (or that
draining is complete); negative values indicate failure. Call with NULL/zero
input only at the real end of the source, repeatedly, to drain reordered frames.
The returned tightly packed YUV420 frame remains owned by the decoder. Its
color_matrix and full_range fields describe conversion to RGB.

The private runtime uses SDOS allocations and scalar x87 math, with no Linux
TLS, system calls, host libc, or host libm. The library is still ring-0 code in
this experimental OS, not a security sandbox for hostile media.

FFmpeg and stb source/version/license details are in vendor.json and
vendorcfg.json. Vendor object caches are in build/vendor/ffmpeg; their input
hashes come from compiler dependency files. Decoder wrapper changes do not
recompile FFmpeg or BearSSL. Removing that cache rebuilds it with two jobs.

Validation: tests/h264_decode_test.sh loads the actual SDOS ELF libraries at
runtime, decodes every MP4 sample, drains B-frames, checks allocation cleanup,
and compares the first six YUV frames with an independent FFmpeg invocation.
