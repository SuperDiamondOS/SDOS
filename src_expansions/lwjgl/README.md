# LWJGL for SDOS

LWJGL 2.9.3 and 3.3.3 with OpenGL and OpenAL for the Java of `src_expansions/openjdk` (x86_64), and
LWJGL 3.4.3 with SDL, OpenGL, Vulkan and shaderc for Java 25 (`vendor/lwjgl34`):

```sh
EXPANSIONS='openjdk;lwjgl' ARCH=x86_64 ./build.sh
ARCH=x86_64 SDOS_FS_SIZE_MB=512 ./package.sh --mbr-img
```

It has no program of its own. SDOS has no loadable libraries for Java, so the build of
OpenJDK links LWJGL's native side in when this expansion is selected too. `./build.sh`
in this folder builds the two together, without the rest of SDOS.

In SDOS (in the desktop, or in a terminal without it):

```
JAVAC -cp /SDOS/PROGRAMS/OPENJDK/jars/lwjgl.jar:/SDOS/PROGRAMS/OPENJDK/jars/lwjgl_util.jar /SDOS/EXAMPLES/JAVA/Cube.java -d .
JAVA -cp .:/SDOS/PROGRAMS/OPENJDK/jars/lwjgl.jar:/SDOS/PROGRAMS/OPENJDK/jars/lwjgl_util.jar Cube
```

Programs for LWJGL 3 use `lwjgl3.jar` instead, with the parts core, GLFW, OpenGL, OpenAL, stb,
FreeType and tinyfd (which only prints its messages). A program uses one of the two versions,
not both at once.

What there is:

- OpenGL 2.1 with shaders (GLSL 1.20), four texture units, buffer and query objects, stencil,
  clip planes, 1D, 3D, cube and depth textures, framebuffer objects with one colour.
- OpenGL 3.2 and 3.3 with GLSL 1.50 and 3.30 for programs that ask for it (LWJGL 3, `glfwWindowHint`):
  vertex array objects, whole-number attributes, instances, base vertex, mapped ranges, fences, uniform
  blocks (std140), buffer textures, sampler objects, time queries. The functions of geometry shaders,
  transform feedback and multisample textures are missing or report an error, so it is less than a
  complete 3.3.
- Five parts of OpenGL 4 as extensions (`gl4.h`): `GL_ARB_base_instance`, `GL_ARB_draw_indirect`,
  `GL_ARB_multi_draw_indirect`, `GL_ARB_texture_storage`, `GL_ARB_vertex_attrib_binding`. It is not
  OpenGL 4: the version that programs see stays 3.3.
- Vulkan 1.2 (`vulkan.c`, `spirv.c`) for LWJGL 3.4, on top of the same renderer: it covers what
  Minecraft 26 asks for. Compute, storage images, multisampling, several colour targets and array
  textures are missing, so it is not a complete 1.2 either. Pictures of floats keep only 0 to 1, in
  steps of 1/255, so Minecraft's "improved transparency" is not drawn as it should be.
- Triangles that a vertex shader makes from buffers are kept as long as those buffers stay the same
  (`glfetch.h`), so a world that stands still costs less.
- The blocks of Minecraft's world (1.21.6 and later, on the Radeon) do not run their shaders for each
  face: `glscene.h` works out once for a section what stays the same and does the rest four corners
  at a time. It compares itself with the shaders in every draw and steps aside if they say
  something else. Colours may differ by one step of 255.
- Buffers get memory as they are filled, not when they are made: Minecraft 26 makes some of 64 MiB
  and uses a small part.
- Not there: more than one draw buffer, multisampling, compressed textures; accumulation, evaluators, selection, feedback and stipples
  exist and do nothing. It is not certified: `glwide.h` lists the details.
- One window of a fixed size, one OpenGL context. Exact colours where the display adapter can
  show them, otherwise the 256 colours of the SDOS desktop.
- Keyboard, mouse with three buttons, mouse grabbing. No wheel, no own cursor shapes.
- OpenAL 1.1 with one device and one context, 256 sources, and the extensions for the linear,
  the exponential and each source's own distance model. No recording, no EFX.
- No OpenCL, OpenGL ES, pbuffers, AWT canvas or game controllers.

`GPU VULKAN 2D|3D|TEST [RADEON|SOFTWARE] [SECONDS]` tries Vulkan without Java: a flat and a turning
picture with their speed, or 26 checks. It starts `VULKAN.BIN`, which comes with this expansion
(`vendor/sdvulkan`).

A Radeon HD 8570M (Lenovo G510) draws the triangles; on every other computer the processor does,
so expect few pictures per second there. The card does what Minecraft up
to 1.16 draws, and shader programs whose fragment shader takes one texel at most and makes a sum
`texel * a + b` of it (`glquick.h`); their vertex shaders run on the processor. Anything else (other
shader programs, stencil, a third texture) is drawn by the processor on every computer, and
changing between the two in one picture costs time.
