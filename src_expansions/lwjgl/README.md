# LWJGL for SDOS

LWJGL 2.9.3 with OpenGL and OpenAL for the Java of `src_expansions/openjdk` (x86_64):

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

What there is:

- OpenGL 1.1 with two texture units (`GL_ARB_multitexture`). No shaders, buffer
  objects, framebuffer objects, stencil, clip planes or texture coordinate generation; those
  functions of OpenGL 1.1 exist and do nothing.
- One window of a fixed size, one OpenGL context. Exact colours where the display adapter can
  show them, otherwise the 256 colours of the SDOS desktop.
- Keyboard, mouse with three buttons, mouse grabbing. No wheel, no own cursor shapes.
- OpenAL 1.1 with one device and one context, 256 sources. No recording, no EFX.
- No OpenCL, OpenGL ES, pbuffers, AWT canvas or game controllers.

A Radeon HD 8570M (Lenovo G510) draws the triangles; on every other computer the processor does,
so expect few pictures per second there.
