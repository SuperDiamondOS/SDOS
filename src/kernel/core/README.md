# Kernel core

The kernel core is the collection of privileged, resident SDOS components.
Unlike a `.BIN` application or dynamically loaded `.LIB`, core code is linked
directly into the boot stage, KERNEXT, or a driver that declares it as a
dependency.

Each subdirectory owns one component and keeps its implementation and public
header together. `build.sh` discovers these component directories
automatically. A consumer selects components with `SDOS_EXTRA_CORE` in its
local `build.conf`; BOOT2 uses `BOOT2_EXTRA_CORE` in its own `build.conf`.

Current responsibilities include:

- `disk`, `ata_disk`, and `fat32`: block-device and boot-filesystem access.
- `paging`: page-table and memory-isolation primitives.
- `kernel_api`: system calls, process services, graphics, RTC, and filesystem
  services exported to applications.
- `terminal`: minimal resident text output used before user applications run.
- `mouse`: resident PS/2 and absolute-pointer state exposed through the API.
- `net` and `net_dispatch`: network implementation and dynamic-driver dispatch.
- `types`: common freestanding integer and size definitions.
- `task`: shared cooperative scheduler with i686/x64 context-save code.
- `desktop`: per-process surfaces, composition, focus, cursor and consoles.

Core components are not copied to `dist/i686/filesystem` by themselves. The
binary or library that links a component is the deployable filesystem object.
