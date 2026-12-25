# LWJGL for SDOS

LWJGL 2.9.3 and 3.3.3 with OpenGL and OpenAL for the Java of `src_expansions/openjdk` (x86_64):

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
- Not there: more than one draw buffer, multisampling, compressed textures; accumulation, evaluators, selection, feedback and stipples
  exist and do nothing. It is not certified: `glwide.h` lists the details.
- One window of a fixed size, one OpenGL context. Exact colours where the display adapter can
  show them, otherwise the 256 colours of the SDOS desktop.
- Keyboard, mouse with three buttons, mouse grabbing. No wheel, no own cursor shapes.
- OpenAL 1.1 with one device and one context, 256 sources, and the extensions for the linear,
  the exponential and each source's own distance model. No recording, no EFX.
- No OpenCL, OpenGL ES, pbuffers, AWT canvas or game controllers.

A Radeon HD 8570M (Lenovo G510) draws the triangles; on every other computer the processor does,
so expect few pictures per second there. The card does what Minecraft up
to 1.16 draws, and shader programs whose fragment shader takes one texel at most and makes a sum
`texel * a + b` of it (`glquick.h`); their vertex shaders run on the processor. Anything else (other
shader programs, stencil, a third texture) is drawn by the processor on every computer, and
changing between the two in one picture costs time.
