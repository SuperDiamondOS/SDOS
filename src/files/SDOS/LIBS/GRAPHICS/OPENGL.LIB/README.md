# SDOS MiniGL Subset

`sdgl_api` returns the versioned, context-explicit function table in `sdgl.h`.
The ELF-based KLIB is relocated by the existing library loader; there is no
fixed load address or kernel-linked renderer copy.

This is **not full/conformant OpenGL**. API version 3 keeps the global
`hardware_accelerated` field zero because acceleration is context-specific;
inspect `context.device.capabilities & SDGL_DEVICE_GPU_TRIANGLES` instead.
The current API implements flat-color triangles, depth testing, color/depth
clears and error retrieval. Vertices use Q16 normalized device coordinates
from -65536 to +65536, with -65536 as near depth. The caller supplies projection
and transformation; out-of-range vertices are rejected rather than clipped.
The output uses the existing SDOS 256-color palette. The context accepts at most
1024x1024 pixels; the caller owns its pixel and depth buffers and must keep them
valid until rendering completes. Do not share a context between callers.

`GPU OPENGL 2D` renders DVD glyphs as triangles. `GPU OPENGL 3D` projects a
rotating cube and uses the depth buffer for hidden-surface removal. Both run in
standard movable SDOS windows, with completed-frame presentation and the
unchanged mouse/cursor helpers. These commands are not hardware benchmarks.

On Hainan, the demos default to the experimental Radeon GCN shader backend.
Use `GPU OPENGL 3D SOFTWARE` to request the CPU renderer. The Radeon backend
must pass its physical clear/coverage/depth self-test and does not silently
fall back. The CPU submits vertices, then waits for fenced VRAM readback;
coverage and depth selection execute in a GPU compute shader. It is not a
fixed-function OpenGL driver. The current hardware path supports at most
192 triangles per frame, 1 MiB of 32-bit render-target pixels, and combined
color/depth clears. The CPU still composes the window onto the desktop.
