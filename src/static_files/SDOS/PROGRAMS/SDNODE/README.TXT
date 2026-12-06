SDNode 0.1
==========
NODE /SDOS/EXAMPLES/NODE/HELLO.JS
NODE -e "console.log(1 + 2)"
Escape interrupts a running script.

This is QuickJS with a small Node-style compatibility layer, NOT Node.js/V8.
Classes, modern JavaScript, BigInt, JSON, typed arrays, async functions and
Promises are provided by the real QuickJS engine. CommonJS require supports
relative JS/JSON, package.json main, index.js, node_modules and the global
/SDOS/PROGRAMS/SDNODE/MODULES directory. ES module loading is not wired up yet.

Builtins: console, process, path (POSIX subset), Buffer (UTF-8/hex/latin1),
fs (synchronous files plus Promise wrappers), events, assert, os, timers.
Promise filesystem wrappers still do synchronous disk I/O. Timer precision
depends on the RTC-calibrated CPU clock. nextTick uses the Promise job queue,
not Node's separate priority queue. This is a single-threaded runtime.

No npm CLI, native .node addons, TCP server/listen, workers, child processes,
TLS/HTTP module, or POSIX compatibility yet. Unsupported builtins fail openly.
Countly and MongoDB do NOT run with this initial subset. The public Countly
Lite deployment lists MongoDB, Countly API/frontend, and nginx; ClickHouse
and Kafka are not dependencies of that deployment configuration.

Limits: 32 MiB engine heap, 16 MiB per file read, bounded C stack.
The current RTC-to-Date binding supports 2000 through 2037 in UTC.
Scripts have the caller's filesystem permissions. This is NOT a sandbox.

Architecture direction
----------------------
Keep the standalone i686 OS and dist/i686 outputs supported.
A future x86_64 build belongs in dist/x86_64 and must also support i686 apps
using CPU compatibility mode AND a 32-bit kernel-API thunk/call bridge.
Keep 32-bit and 64-bit libraries separate: pointer sizes and calling
conventions differ. Do not execute today's ELF32 libraries as 64-bit code.
Long mode, a 64-bit IDT, per-process address spaces, syscall ABI and driver
porting are still required. No x86_64 image is implemented in this milestone.
