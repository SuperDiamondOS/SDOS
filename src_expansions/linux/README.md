# Linux programs on SDOS (`EXPANSIONS=linux`)

`LINUX.BIN` runs unchanged x86_64 Linux programs: no source, no new build. Programs with
text, X11 programs and Wayland programs work; windows appear on the SDOS desktop.

```text
LINUX busybox ls -l /
LINUX bash /root/script.sh
LINUX xmessage -buttons Yes,No Hello
LINUX weston-simple-shm
LINUX -t PROGRAM      shows system calls that are missing     -T: all of them
```

## The folder LINUX

It looks like the root of a Linux system to the program: `/LINUX` on the system disk, or
`LINUX` on another mounted drive. Nothing in it comes with SDOS except `etc/`. Copy a
program and its libraries there from any x86_64 Linux distribution, in the same places:

```text
/LINUX/lib64/ld-linux-x86-64.so.2          dynamic linker (musl programs: lib/ld-musl-x86_64.so.1)
/LINUX/lib/x86_64-linux-gnu/libc.so.6 ...  libraries: see `ldd PROGRAM` on Linux
/LINUX/usr/bin/PROGRAM
```

The matching files of a whole small distribution work too. A path that does not exist
there is looked up on SDOS itself, so programs can open `/home` and other drives.

## How it works

It is a translation layer, not a virtual machine, so programs run at full speed.

- The kernel sends a `SYSCALL` instruction outside its own libraries to the handler that
  the program set (`KernelApi.thread_set_syscall_handler`).
- `linux.c` includes `vendor/musl/build/sdos/posix.c`, which already carries out Linux
  system calls for the programs ported to SDOS, and adds what those never use: the ELF
  loader, thread pointers, unix sockets with descriptor passing, memfd, timerfd, `/proc`.
- `x11.h` is an X11 server (core protocol) and `wayland.h` a Wayland compositor. They live
  inside the program's own memory; both draw into one SDOS window (`window.h`).

## Limits

- x86_64 only. 32-bit x86 and ARM programs do not run, on any version of SDOS.
- Programs that cannot be moved (not PIE) must fit between 4 MiB and 8 MiB, one at a time.
- No AVX (the kernel does not save its registers), no OpenGL/Vulkan, no sound, no pseudo
  terminals, no X11 extensions (so no RENDER: Xft text needs it), no clipboard between
  programs. Each program has its own X11 and Wayland server.
- A program started while no desktop runs gets a screen of the size in the GUI settings; start the
  desktop first (`GUI`) for all of it. Programs may need data files too (Weston's crash without
  `/usr/share/weston`), and fonts in `/usr/share/fonts` for text drawn by themselves.
- Signals run on the first thread. `fork()` copies memory; the parent stands still until the
  child ends or starts another program.
- All memory can be read, written and run; there is no protection between a program and its
  translation layer, and SDOS' own files are visible to it.

## Tests

`vendor/linux/tests/linux_test.c` checks threads, processes, signals, epoll, shared memory, descriptor
passing and files. Build it on Linux (`gcc linux_test.c -lm -lpthread`), run it there
and with `LINUX`. `fonts.h` is made by `vendor/linux/build/pcf2h.py` from X.Org's public-domain
misc-fixed fonts.
