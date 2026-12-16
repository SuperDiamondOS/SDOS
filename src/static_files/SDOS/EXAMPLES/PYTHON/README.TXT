SDPython 0.5
============
From-scratch, dependency-free Python SUBSET, not CPython.

Layout and commands:
  /SDOS/PROGRAMS/SDPYTHON/BIN/PYTHON.BIN
  /SDOS/PROGRAMS/SDPYTHON/MODULES/*.py and *.LIB
  PYTHON /SDOS/EXAMPLES/PYTHON/HELLO.PY
  PYTHON /SDOS/EXAMPLES/PYTHON/FLOATS.PY
  PYTHON /SDOS/EXAMPLES/PYTHON/MODULES.PY
  PYTHON /SDOS/EXAMPLES/PYTHON/TKDEMO.PY
  PYTHON /SDOS/EXAMPLES/PYTHON/PGDEMO.PY
  PYTHON -c print(5 / 2)
  PYTHON --help
  SDPYTHON is also a terminal alias. Escape interrupts execution/input.
  Relative script paths resolve from /. No REPL or script arguments yet.

Language:
  Checked int32, software binary64 floats, bool, None, strings, lists,
  parenthesized tuples, bytes, insertion-ordered dictionaries, ranges, functions.
  + - * / // % **, comparisons/chains, in/not in, and/or/not.
  Assignment, += -= *= /= //= %=; list/dict item and module attribute assignment.
  Indexing, negative indexes, sequence slicing [start:stop:step].
  Lists/tuples/strings/bytes concatenate and repeat. list.append works.
  str.encode() and bytes.decode() copy 8-bit text; str/bytes.find(sub).
  dict.get/pop/keys/values/items; keys/values/items return LIST SNAPSHOTS,
  not CPython dynamic view objects. Immutable tuple keys work.
  if/elif/else, while, for over sequences/ranges/dict keys, break/continue/pass.
  def, return, closures, recursion, default/keyword args for Python functions.
  Defaults evaluate once at definition time, including mutable defaults.
  try/except/else/finally, exception aliases/tuples, raise, bare raise, assert.
  Builtin exception hierarchy only; no custom exception classes or tracebacks.
  import name, import name as alias, from name import value as alias.
  Packages: import a.b.c (binds a), import a.b as m, from a.b import c, where
  c may be a submodule. a/b.PY, a/b/__init__.PY, a/b.LIB or a plain directory.
  No relative imports or import *.
  Comments, LF/CRLF, multiline bracket expressions, space indentation.
  Compound bodies begin on the next line. One statement per line.
  Classes, instance/class attributes, bound methods, __init__, single inheritance,
  super(), selected special methods and Tk-style GUI: see TKINTER.TXT.
  __getattr__(self, name) runs for missing non-dunder attributes.
  Strings/bytes: quotes, backslash, \n, \r, \t, \xHH. Bytes index to integers.

Builtins:
  print, input, len, range, str, int, float, bool, abs, list, tuple, dict, bytes.
  Constructors take zero/one positional argument. dict accepts another dict or
  an iterable of 2-element lists/tuples. bytes accepts an integer count or an
  iterable of integers in 0..255, not an encoding argument yet.
  print uses spaces and newline; no sep/end keywords.
  Native functions accept positional arguments, except Tk and selected pygame APIs.

Floats:
  3.14, .5, 1., 1e3, float("1.25"), float("inf"), float("nan").
  Mixed arithmetic widens to float. / always returns float; // and % use
  Python floor/sign rules. int(float) truncates toward zero within int32.
  Signed zero and subnormals work; ordinary binary rounding is visible.
  ** requires an integral int32 exponent, including negative exponents.
  Powers use repeated multiplication, not correctly-rounded libm pow.
  No fractional powers, complex numbers or round(). Decimal coefficient limit:
  1100 significant digits. Shortest rounded round-trip decimal formatting.

Modules:
  sys, os, os.path, time, _socket, _thread, asyncio and __main__ are already in
  sys.modules. Disk modules load ON IMPORT, not just because their files exist.
  sys.path starts with the script directory and installed MODULES folder.
  Local .PY precedes .LIB in each directory. sys.path is editable.
  Repeated imports return the cached module; failed imports leave no entry.
  Module globals are isolated. Circular imports see partial initialization.
  .LIB files must export sdpython_module and implement SDPython ABI 1.
  Ordinary SDOS drivers/libraries and CPython extensions are NOT compatible.
  NATIVE.LIB is a real position-independent example: native.double_value(21).

Builtin module APIs:
  pygame: native software game/drawing subset; see PYGAME.TXT for API and limits.
  sys: modules, path, argv (script name only), executable, platform, version, exit.
  os: name, sep, getcwd, chdir, listdir, mkdir, rmdir, remove/unlink, rename, getpid.
  os.path: isfile, isdir. chdir changes only this interpreter's working directory.
  time: time(), sleep(seconds), currently coarse RTC-second resolution.
  _socket: connect(host, port[, timeout_ms]), send(bytes),
    recv(size[, timeout_ms]), close(), gethostbyname(host). Default timeout 3000ms.
    One outgoing TCP connection, up to 64 KiB per recv; blocking calls.
    No listen/accept/UDP, TLS or socket objects yet.
  socket.py wraps these functions with Python default/keyword arguments.
  _thread: get_ident(), available=False. start_new_thread and allocate_lock raise
    NotImplementedError. threading.py is a capability wrapper, NOT real threads.
  _sdserial: USB serial adapters through /SDOS/LIBS/USB/SERIAL.LIB:
    list_ports() -> [("0:5", host, port, vid, pid, chip, is_serial)],
    open(host, port, baud) -> handle, write(handle, bytes), read(handle, size,
    timeout_ms) -> bytes, set_baudrate(handle, baud), close(handle).
  serial (MODULES/serial): pyserial-compatible subset, see USBSER.PY.
    serial.Serial(port, baudrate, timeout=...) with read, read_until, readline,
    readlines, read_all, write, in_waiting, reset_input_buffer, close, is_open.
    serial.tools.list_ports.comports() -> device, description, hwid, vid, pid.
    Ports are "host:port" as USBMNGR lists them, or USB0/COM1. 8N1 only.
    SerialException is OSError (no custom exception classes).
  asyncio: available=False; run/create_task/sleep raise NotImplementedError.
    There is no coroutine scheduler or async/await support yet.

Remaining roadmap:
  Unpacking, *args/**kwargs, remaining object-model features, iterators and GC.
  Also missing: sets, bytearray/memoryview, slice assignment, comprehensions,
  lambda, yield, decorators, with, global/nonlocal, del, match, walrus, annotations,
  file objects and most of the standard library.
  No Unicode character semantics, f-strings or triple-quoted/raw strings.

Limits:
  64 KiB per source file, 8 MiB arena, 16 arguments/parameters, 32 internal
  nesting levels, 65536 sequence/dict entries, 511 ASCII input characters,
  32 native libraries. All interpreter allocations remain until run ends.
  Owned memory/native-library/TCP cleanup runs on completion, errors and Escape.
  NOT a security sandbox: native libraries execute ring-0 machine code.

Place modules beside scripts or in MODULES. For permanent image inclusion,
put .py files under src/static_files at the corresponding filesystem path.
