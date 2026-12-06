# SDPython 0.3

From-scratch, dependency-free SDOS Python subset, installed at
`/SDOS/PROGRAMS/SDPYTHON/BIN/PYTHON.BIN`. Terminal aliases: PYTHON and SDPYTHON.
No CPython or third-party interpreter/vendor dependencies.

## Layout

- main.c: SDOS console, file, RTC, native-library and TCP host adapter.
- python.h: portable host interface; optional PyServices callbacks.
- runtime.c: bounded arena, errors, cancellation and cleanup.
- lexer.c, parser.c: indentation-sensitive syntax and AST.
- evaluate.c: values, scopes, functions, containers, slices and builtins.
- exceptions.inc: evaluator-level exception propagation and finally handling.
- modules.inc: import cache, source/native modules and builtin OS modules.
- internal.h: private runtime structures.
- py_float.c, py_float.h: integer-only software binary64 implementation.
- native.h: SDPython native extension ABI 1, not the CPython C API.
- build.conf, user_bin.ld: modular build metadata and linker layout.

The .inc units share evaluator-private helpers and are included once by
evaluate.c. The modular builder hashes the entire binary source folder.

## Imports And Native ABI

Search order is the script directory, then /SDOS/PROGRAMS/SDPYTHON/MODULES.
Within each directory .PY precedes .LIB. sys.path is mutable. Builtins register
immediately; files execute only on import. sys.modules caches loaded modules,
including partially initialized circular imports; failed modules are removed.
Module environments, source and ASTs remain owned until run cleanup.

This uses the basic [Python import-cache model](https://docs.python.org/3/reference/import.html),
not the full importlib protocol. Packages and dotted imports are future work.
os.path is accessible as an attribute of the builtin os module.

sys, os, time and _socket expose documented API subsets. _thread and asyncio
reserve module names with available=False: thread/coroutine creation explicitly
raises NotImplementedError. There is no safe shared-heap kernel thread API yet.
socket.py and threading.py are source wrappers. TCP uses the kernel's existing
single blocking outgoing connection, not an isolated multi-socket stack. RTC
time has one-second resolution; fractional sleeps round up to coarse seconds.

Native .LIB files export sdpython_module(), returning SdpyModule from native.h:
magic, ABI version 1, descriptor size and up to 64 named function descriptors.
Arguments/results support None, int32, bool, binary64 bits, strings and bytes.
Returned strings/bytes must stay valid until the caller copies them. Modules
stay loaded until interpreter cleanup. Invalid descriptors are rejected, but
this cannot sandbox malicious machine code in a ring-0 environment.
The sibling MODULES/NATIVE.LIB source is a real position-independent example
exporting double_value(int). No kernel/driver changes are needed for this ABI.

## Compatibility And Verification

See /SDOS/EXAMPLES/PYTHON/README.TXT for the supported syntax/APIs and limits.
Notable differences: parenthesized tuples, dict keys/items/values return list
snapshots rather than views, keywords on Python functions and Tk options,
int32 limits, integral-only float powers, no full object model or tracing GC.

Version 0.4 adds single-inheritance classes and a native Tk-style GUI subset.

Version 0.5 adds the built-in pygame-compatible software graphics subset.
`pygame.inc` and `pygame_calls.inc` bind native surfaces/Rects/events/timing;
`pg_raster.c` clips software drawing and blits; `sdgui.c` presents completed
frames through the existing SDOS GUI backend. No kernel/mouse-driver changes.
See `src/static_files/SDOS/EXAMPLES/PYTHON/PYGAME.TXT` for the supported API,
limits and `PGDEMO.PY`. `tests/python_pygame_test.c` exercises raster bounds,
input, display lifetime, pixel-buffer cleanup and a 2000-frame loop.
`classes.inc` implements instances, method binding, `super`, class checks and
selected special methods. `tkinter.inc` owns the retained widget model, layout,
events and callbacks. `tk_host.h` is its portable snapshot/input contract;
`sdgui.c` reuses the existing GUI helpers with private framebuffers and display
restoration. The public `tkinter.py` is ordinary Python code, so its widgets
can be subclassed. See the shipped TKINTER.TXT for exact APIs and limitations.

The arena retains temporaries/scopes until exit, bounded at 8 MiB. Owned memory,
native modules and TCP state are cleaned on completion, errors and Escape.
This interpreter is not a security boundary for hostile code.

Debian WSL:
```sh
sh tests/python_test.sh
sh build.sh
sh package.sh --mbr-img
sh tests/python_verify_image.sh
```

After an initial OS build, tests/python_build.sh rebuilds SDPython, its terminal
alias and NATIVE.LIB without rebuilding the kernel/drivers. It installs static
modules/examples and invalidates affected normal-build cache stamps.

PowerShell: ./tests/python_boot_smoke.ps1 tests IDE and USB snapshots with
native Windows QEMU. Host tests cover 32-bit, ASan/UBSan, CPython comparisons,
malformed input, allocation failures, imports/cycles, native rejection/cleanup,
mocked TCP, exceptions, slices and default/keyword arguments.
