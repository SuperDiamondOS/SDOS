static const struct PyServices* services(Runtime* r) { return r->host->services; }
static Value module_new(Runtime* r, const char* name, Env* env) {
    Value v = object(r, V_MODULE); if (r->failed) return none;
    v.object->closure = env ? env : py_alloc(r, sizeof(Env));
    if (r->failed) return none;
    v.object->closure->parent = r->builtins;
    Value key = string(r, name, py_length(name));
    if (!r->failed) {
        set(r, v.object->closure, "__name__", 8, key);
        dict_set(r, r->modules, key, v);
    }
    return v;
}
static void module_value(Runtime* r, Value module, const char* name, Value value) {
    if (!r->failed) set(r, module.object->closure, name, py_length(name), value);
}
static void module_function(Runtime* r, Value module, const char* name, int id) {
    module_value(r, module, name, (Value){V_BUILTIN, id, 0, 0});
}
static int c_text(Runtime* r, Value v, const char** out) {
    if (v.type != V_STRING) { fail(r, "TypeError", "expected a string"); return 0; }
    for (unsigned i = 0; i < v.object->length; i++) if (!v.object->text[i]) {
        fail(r, "ValueError", "embedded NUL is not allowed here"); return 0;
    }
    *out = v.object->text; return 1;
}
static int path_resolve(Runtime* r, const char* name, char out[512]) {
    char joined[1024]; unsigned used = 0;
    if (*name != '/') {
        while (r->cwd[used]) { joined[used] = r->cwd[used]; used++; }
        if (used && joined[used - 1] != '/') joined[used++] = '/';
    }
    while (*name) {
        if (used + 1 == sizeof(joined)) { fail(r, "ValueError", "path too long"); return 0; }
        joined[used++] = *name++;
    }
    joined[used] = 0; out[0] = '/'; unsigned at = 1, i = 0;
    while (i < used) {
        while (joined[i] == '/') i++;
        unsigned start = i; while (i < used && joined[i] != '/') i++;
        unsigned n = i - start; if (!n) break;
        if (n == 1 && joined[start] == '.') continue;
        if (n == 2 && joined[start] == '.' && joined[start + 1] == '.') {
            if (at > 1) { at--; while (at > 1 && out[at - 1] != '/') at--; }
            continue;
        }
        if (at + n + 1 >= 512) { fail(r, "ValueError", "path too long"); return 0; }
        for (unsigned j = 0; j < n; j++) out[at++] = joined[start + j];
        out[at++] = '/';
    }
    if (at > 1) at--;
    out[at] = 0; return 1;
}
static void init_modules(Runtime* r, Env* global) {
    r->cwd[0] = '/'; r->cwd[1] = 0;
    r->modules = object(r, V_DICT); r->path = object(r, V_LIST); if (r->failed) return;
    const char* filename = r->filename; unsigned end = 0;
    for (unsigned i = 0; filename[i]; i++) if (filename[i] == '/') end = i;
    Value directory = end ? string(r, filename, end) : string(r, "/", 1);
    append(r, r->path.object, directory);
    const char* module_dir = "/SDOS/PROGRAMS/SDPYTHON/MODULES";
    append(r, r->path.object, string(r, module_dir, py_length(module_dir)));
    Value main = module_new(r, "__main__", global);
    module_value(r, main, "__file__", string(r, filename, py_length(filename)));
    Value sys = module_new(r, "sys", 0);
    module_value(r, sys, "modules", r->modules); module_value(r, sys, "path", r->path);
    module_value(r, sys, "platform", string(r, "sdos", 4));
    module_value(r, sys, "version", string(r, "SDPython 0.5 (Python subset)", sizeof("SDPython 0.5 (Python subset)")-1));
    const char* executable = "/SDOS/PROGRAMS/SDPYTHON/BIN/PYTHON.BIN";
    module_value(r, sys, "executable", string(r, executable, py_length(executable)));
    Value argv = object(r, V_LIST);
    if (!r->failed) append(r, argv.object, string(r, filename, py_length(filename)));
    module_value(r, sys, "argv", argv); module_function(r, sys, "exit", B_SYS_EXIT);
    Value os = module_new(r, "os", 0);
    module_value(r, os, "name", string(r, "sdos", 4)); module_value(r, os, "sep", string(r, "/", 1));
    module_function(r, os, "getcwd", B_GETCWD); module_function(r, os, "chdir", B_CHDIR);
    module_function(r, os, "listdir", B_LISTDIR); module_function(r, os, "mkdir", B_MKDIR);
    module_function(r, os, "rmdir", B_RMDIR); module_function(r, os, "remove", B_REMOVE);
    module_function(r, os, "unlink", B_REMOVE); module_function(r, os, "rename", B_RENAME);
    module_function(r, os, "getpid", B_GETPID);
    Value path = module_new(r, "os.path", 0);
    module_function(r, path, "isdir", B_ISDIR); module_function(r, path, "isfile", B_ISFILE);
    module_value(r, os, "path", path);
    Value time = module_new(r, "time", 0);
    module_function(r, time, "time", B_TIME); module_function(r, time, "sleep", B_SLEEP);
    Value thread = module_new(r, "_thread", 0);
    module_function(r, thread, "get_ident", B_GETPID);
    module_function(r, thread, "start_new_thread", B_UNAVAILABLE);
    module_function(r, thread, "allocate_lock", B_UNAVAILABLE);
    module_value(r, thread, "available", boolean(0));
    Value async = module_new(r, "asyncio", 0);
    module_function(r, async, "run", B_UNAVAILABLE); module_function(r, async, "create_task", B_UNAVAILABLE);
    module_function(r, async, "sleep", B_UNAVAILABLE); module_value(r, async, "available", boolean(0));
    Value socket = module_new(r, "_socket", 0);
    module_function(r, socket, "connect", B_CONNECT); module_function(r, socket, "send", B_SEND);
    module_function(r, socket, "recv", B_RECV); module_function(r, socket, "close", B_CLOSE);
    module_function(r, socket, "gethostbyname", B_RESOLVE);
    module_value(r, socket, "available", boolean(services(r) && services(r)->tcp));
    module_value(r, socket, "max_connections", integer(1));
    Value ser = module_new(r, "_sdserial", 0);
    module_function(r, ser, "list_ports", B_SER_LIST); module_function(r, ser, "open", B_SER_OPEN);
    module_function(r, ser, "write", B_SER_WRITE); module_function(r, ser, "read", B_SER_READ);
    module_function(r, ser, "set_baudrate", B_SER_BAUD); module_function(r, ser, "close", B_SER_CLOSE);
    module_value(r, ser, "available", boolean(services(r) && services(r)->serial));
    init_tk(r);
    init_pygame(r);
}
/* _sdserial: thin binding of SDOS SERIAL.LIB. serial/__init__.py builds the
   pyserial-compatible Serial class on top of it. */
static Value serial_tuple(Runtime* r, Value* items, unsigned count) {
    Value t = object(r, V_LIST);
    for (unsigned i = 0; i < count && !r->failed; i++) append(r, t.object, items[i]);
    t.type = V_TUPLE; return t;
}
static int serial_handle(Runtime* r, Value v) {
    if (integral(v)) for (int i = 0; i < r->serial_count; i++) if (r->serial_handles[i] == v.number) return v.number;
    fail(r, "OSError", "serial port is not open"); return 0;
}
static Value serial_builtin(Runtime* r, int id, Value* args, unsigned count) {
    const struct PyServices* s = services(r); void* ctx = r->host->context;
    if (!s || !s->serial) { fail(r, "OSError", "USB serial is unavailable on this host"); return none; }
    int rc = 0;
    if (id == B_SER_LIST) {
        if (!argc_check(r, count, 0, 0)) return none;
        struct PySerialPort ports[32];
        int n = s->serial(ctx, PY_SERIAL_LIST, 0, 0, 0, ports, 32);
        Value list = object(r, V_LIST);
        for (int i = 0; i < n && !r->failed; i++) {
            char device[24]; unsigned at = 0; unsigned parts[2] = {ports[i].host, ports[i].port};
            for (int p = 0; p < 2; p++) {
                char digits[12]; int d = 0; unsigned v = parts[p];
                do { digits[d++] = (char)('0' + v % 10); v /= 10; } while (v);
                while (d) device[at++] = digits[--d];
                if (!p) device[at++] = ':';
            }
            Value item[7] = {string(r, device, at), integer((int)ports[i].host), integer((int)ports[i].port),
                integer((int)ports[i].vendor), integer((int)ports[i].product),
                string(r, ports[i].chip, py_length(ports[i].chip)), boolean(ports[i].serial)};
            append(r, list.object, serial_tuple(r, item, 7));
        }
        return list;
    }
    if (id == B_SER_OPEN) {
        if (!argc_check(r, count, 3, 3)) return none;
        if (!integral(args[0]) || !integral(args[1]) || !integral(args[2]) || args[0].number < 0 || args[1].number < 1 || args[2].number < 1) {
            fail(r, "ValueError", "open(host, port, baudrate) needs positive integers"); return none;
        }
        if (r->serial_count == 8) { fail(r, "OSError", "too many open serial ports"); return none; }
        rc = s->serial(ctx, PY_SERIAL_OPEN, 0, (unsigned)args[0].number, (unsigned)args[1].number, 0, (unsigned)args[2].number);
        if (rc > 0) { r->serial_handles[r->serial_count++] = rc; return integer(rc); }
    } else if (id == B_SER_CLOSE) {
        if (!argc_check(r, count, 1, 1)) return none;
        int h = serial_handle(r, args[0]); if (r->failed) return none;
        for (int i = 0; i < r->serial_count; i++) if (r->serial_handles[i] == h) r->serial_handles[i] = r->serial_handles[--r->serial_count];
        s->serial(ctx, PY_SERIAL_CLOSE, h, 0, 0, 0, 0); return none;
    } else if (id == B_SER_BAUD) {
        if (!argc_check(r, count, 2, 2)) return none;
        int h = serial_handle(r, args[0]); if (r->failed) return none;
        if (!integral(args[1]) || args[1].number < 1) { fail(r, "ValueError", "invalid baud rate"); return none; }
        rc = s->serial(ctx, PY_SERIAL_BAUD, h, (unsigned)args[1].number, 0, 0, 0);
        if (rc >= 0) return none;
    } else if (id == B_SER_WRITE) {
        if (!argc_check(r, count, 2, 2)) return none;
        int h = serial_handle(r, args[0]); if (r->failed) return none;
        if (!text_value(args[1])) { fail(r, "TypeError", "write requires bytes"); return none; }
        rc = s->serial(ctx, PY_SERIAL_WRITE, h, 0, 0, args[1].object->text, args[1].object->length);
        if (rc >= 0) return integer(rc);
    } else if (id == B_SER_READ) {
        /* read(handle, size, timeout_ms): waits in short steps so Escape
           still stops the script. Returns what arrived, possibly empty bytes. */
        if (!argc_check(r, count, 3, 3)) return none;
        int h = serial_handle(r, args[0]); if (r->failed) return none;
        if (!integral(args[1]) || args[1].number < 0 || args[1].number > 65536 || !integral(args[2]) || args[2].number < 0) {
            fail(r, "ValueError", "read(handle, size 0..65536, timeout_ms >= 0)"); return none;
        }
        Value v = string(r, 0, (unsigned)args[1].number); if (r->failed) return none;
        v.type = V_BYTES;
        unsigned want = (unsigned)args[1].number, got = 0, left = (unsigned)args[2].number;
        for (;;) {
            unsigned step = left > 50 ? 50 : left;
            rc = want > got ? s->serial(ctx, PY_SERIAL_READ, h, step, 0, v.object->text + got, want - got) : 0;
            if (rc < 0) break;
            got += (unsigned)rc; left -= step;
            if (got == want || !left || !py_tick(r)) { v.object->length = got; return r->failed ? none : v; }
        }
    }
    if (rc < 0) fail(r, "OSError", s->serial_error ? s->serial_error(ctx, rc) : "serial operation failed");
    else fail(r, "OSError", "serial operation failed");
    return none;
}
static Value module_builtin(Runtime* r, int id, Value* args, unsigned count) {
    const struct PyServices* s = services(r); void* ctx = r->host->context;
    if (id >= B_SER_LIST && id <= B_SER_CLOSE) return serial_builtin(r, id, args, count);
    if (id == B_UNAVAILABLE) { fail(r, "NotImplementedError", "SDPython has no thread/coroutine scheduler yet"); return none; }
    if (id == B_SYS_EXIT) {
        if (!argc_check(r, count, 0, 1)) return none;
        Value message = count ? builtin(r, (Value){V_BUILTIN, B_STR, 0, 0}, args, 1) : string(r, "", 0);
        if (!r->failed) {
            r->exit_code = !count || args[0].type == V_NONE ? 0 : integral(args[0]) ? args[0].number : 1;
            r->exit_message = count && args[0].type != V_NONE && !integral(args[0]);
            fail(r, "SystemExit", message.object->text);
        }
        return none;
    }
    if (id == B_GETCWD) { if (!argc_check(r, count, 0, 0)) return none; return string(r, r->cwd, py_length(r->cwd)); }
    if (id == B_TIME || id == B_SLEEP) {
        if (!argc_check(r, count, id == B_SLEEP ? 1 : 0, id == B_SLEEP ? 1 : 0)) return none;
        if (!s || !s->clock_seconds) { fail(r, "OSError", "RTC clock is unavailable"); return none; }
        unsigned start = s->clock_seconds(ctx);
        if (!start) { fail(r, "OSError", "RTC could not be read"); return none; }
        if (id == B_TIME) return floating(pf_add(pf_mul(pf_int((int)(start >> 1)), pf_int(2)), pf_int((int)(start & 1))));
        if (!numeric(args[0]) || pf_nan(real(args[0])) || pf_compare(real(args[0]), 0) < 0) { fail(r, "ValueError", "sleep requires nonnegative finite seconds"); return none; }
        int seconds; PyFloat f = real(args[0]);
        if (!pf_to_int(f, &seconds) || seconds == PY_INT_MAX) { fail(r, "OverflowError", "sleep duration too large"); return none; }
        if (pf_compare(f, pf_int(seconds)) > 0) seconds++;
        while ((unsigned)(s->clock_seconds(ctx) - start) < (unsigned)seconds && py_tick(r)) if (s->poll) s->poll(ctx);
        return none;
    }
    if (id >= B_CONNECT) {
        if (!s || !s->tcp) { fail(r, "OSError", "TCP services are unavailable"); return none; }
        unsigned n = 0, timeout = 3000; int rc;
        if (id == B_CONNECT) {
            if (!argc_check(r, count, 2, 3)) return none;
            const char* host; if (!c_text(r, args[0], &host)) return none;
            if (!integral(args[1]) || args[1].number < 1 || args[1].number > 65535) { fail(r, "ValueError", "invalid TCP port"); return none; }
            if (count == 3) {
                if (!integral(args[2]) || args[2].number < 1) { fail(r, "ValueError", "timeout must be positive milliseconds"); return none; }
                timeout = (unsigned)args[2].number;
            }
            if (r->socket_open) { fail(r, "OSError", "only one TCP connection is supported; close it first"); return none; }
            rc = s->tcp(ctx, 0, host, (unsigned)args[1].number, 0, 0, &n, timeout);
            if (!rc) r->socket_open = 1;
        } else if (id == B_CLOSE) {
            if (!argc_check(r, count, 0, 0)) return none;
            rc = r->socket_open ? s->tcp(ctx, 3, 0, 0, 0, 0, &n, 0) : 0; r->socket_open = 0;
        } else if (id == B_RESOLVE) {
            if (!argc_check(r, count, 1, 1)) return none;
            const char* host; if (!c_text(r, args[0], &host)) return none;
            char text[16]; rc = s->tcp(ctx, 4, host, 0, text, sizeof(text), &n, timeout);
            if (!rc && n < sizeof(text)) return string(r, text, n);
        } else {
            if (!r->socket_open) { fail(r, "OSError", "TCP is not connected"); return none; }
            if (id == B_SEND) {
                if (!argc_check(r, count, 1, 1)) return none;
                if (args[0].type != V_BYTES) { fail(r, "TypeError", "send requires bytes"); return none; }
                rc = s->tcp(ctx, 1, 0, 0, args[0].object->text, args[0].object->length, &n, timeout);
                if (!rc && n <= args[0].object->length) return integer((int)n);
            } else {
                if (!argc_check(r, count, 1, 2)) return none;
                if (!integral(args[0]) || args[0].number < 0 || args[0].number > 65536) { fail(r, "ValueError", "recv size must be 0..65536"); return none; }
                if (count == 2) {
                    if (!integral(args[1]) || args[1].number < 1) { fail(r, "ValueError", "timeout must be positive milliseconds"); return none; }
                    timeout = (unsigned)args[1].number;
                }
                Value v = string(r, 0, (unsigned)args[0].number); if (r->failed) return none;
                v.type = V_BYTES;
                rc = s->tcp(ctx, 2, 0, 0, v.object->text, v.object->length, &n, timeout);
                if (!rc && n <= v.object->length) { v.object->length = n; return v; }
            }
        }
        if (rc) fail(r, "OSError", "TCP operation failed");
        return none;
    }
    if (!s || !s->os_call) { fail(r, "OSError", "filesystem services are unavailable"); return none; }
    if (id == B_GETPID) { if (!argc_check(r, count, 0, 0)) return none; return integer(s->os_call(ctx, 7, 0, 0)); }
    if (!argc_check(r, count, id == B_LISTDIR ? 0 : 1, id == B_RENAME ? 2 : 1)) return none;
    if (id == B_RENAME && !argc_check(r, count, 2, 2)) return none;
    const char* name = r->cwd; char path[512], second[512];
    if (count && !c_text(r, args[0], &name)) return none;
    if (!path_resolve(r, name, path)) return none;
    if (id == B_LISTDIR) {
        if (!s->list_dir || s->os_call(ctx, 5, path, 0) <= 0) { fail(r, "OSError", "cannot list directory"); return none; }
        Value result = object(r, V_LIST);
        for (unsigned i = 0; !r->failed; i++) {
            char entry[256]; int rc = s->list_dir(ctx, path, i, entry, sizeof(entry));
            if (rc > 0) break;
            if (rc < 0) { fail(r, "OSError", "directory read failed"); break; }
            if (!py_equal_text(entry, py_length(entry), ".", 1) && !py_equal_text(entry, py_length(entry), "..", 2))
                append(r, result.object, string(r, entry, py_length(entry)));
            if (!py_tick(r)) break;
        }
        return result;
    }
    if (id == B_CHDIR) {
        if (s->os_call(ctx, 5, path, 0) <= 0) fail(r, "OSError", "directory does not exist");
        else { unsigned i = 0; do { r->cwd[i] = path[i]; } while (path[i++]); }
        return none;
    }
    if (id == B_RENAME) { if (!c_text(r, args[1], &name) || !path_resolve(r, name, second)) return none; }
    int op = id == B_MKDIR ? 1 : id == B_RMDIR ? 2 : id == B_REMOVE ? 3 : id == B_RENAME ? 4 : id == B_ISDIR ? 5 : 6;
    int rc = s->os_call(ctx, op, path, id == B_RENAME ? second : 0);
    if (op >= 5) return boolean(rc > 0);
    if (rc) fail(r, "OSError", "filesystem operation failed");
    return none;
}
static Value load_source_module(Runtime* r, Value key, const char* path, unsigned length) {
    const struct PyServices* s = services(r);
    if (length > PY_SOURCE_MAX) { fail(r, "ImportError", "module exceeds 64 KiB"); return none; }
    char* source = py_alloc(r, length + 1); if (r->failed) return none;
    unsigned actual = 0;
    if (s->read_file(r->host->context, path, source, length, &actual) || actual != length) { fail(r, "ImportError", "module read failed"); return none; }
    const char* previous_filename = r->filename;
    const char* saved_source = r->source; unsigned saved_length = r->source_length;
    Value file = string(r, path, py_length(path)); if (r->failed) return none;
    r->filename = file.object->text; r->source = source; r->source_length = length;
    Token* tokens = py_lex(r); Node* program = r->failed ? 0 : py_parse(r, tokens);
    Value module = r->failed ? none : module_new(r, key.object->text, 0);
    module_value(r, module, "__file__", file);
    if (!r->failed) execute(r, module.object->closure, program);
    r->source = saved_source; r->source_length = saved_length; r->filename = previous_filename;
    if (r->failed) { int failed = r->failed; r->failed = 0; dict_remove(r, r->modules, key); r->failed = failed; }
    return module;
}
static Value load_native_module(Runtime* r, Value key, const char* path, int handle, int* rejected) {
    const struct PyServices* s = services(r);
    const struct SdpyModule* (*entry)(void) = (const struct SdpyModule* (*)(void))s->lib_export(r->host->context, handle, "sdpython_module");
    const struct SdpyModule* descriptor = entry ? entry() : 0;
    if (!descriptor || descriptor->magic != SDPY_NATIVE_MAGIC || descriptor->abi != 1 || descriptor->size != sizeof(*descriptor) || descriptor->count > 64 || (descriptor->count && !descriptor->exports)) {
        s->lib_close(r->host->context, handle); fail(r, "ImportError", "LIB is not an SDPython ABI-1 module"); *rejected = 1; return none;
    }
    if (r->handle_count == 32) { s->lib_close(r->host->context, handle); fail(r, "ImportError", "too many native modules"); *rejected = 1; return none; }
    r->handles[r->handle_count++] = handle;
    Value module = module_new(r, key.object->text, 0);
    for (unsigned j = 0; j < descriptor->count && !r->failed; j++) {
        const struct SdpyExport* ex = &descriptor->exports[j];
        if (!ex->name || py_length(ex->name) > 127 || !ex->call) { fail(r, "ImportError", "invalid native export"); break; }
        Value fn = object(r, V_NATIVE); if (r->failed) break;
        fn.object->native = ex;
        module_value(r, module, ex->name, fn);
    }
    module_value(r, module, "__file__", string(r, path, py_length(path)));
    if (r->failed) { r->failed = 0; dict_remove(r, r->modules, key); r->failed = 1; }
    return module;
}
/* "a.b.c" imports a, then a.b, then a.b.c, each found as NAME.PY,
   NAME/__init__.PY, NAME.LIB or (namespace package) a plain directory, with
   the dots meaning directories. Each child becomes an attribute of its parent. */
static Value import_module(Runtime* r, const char* name, unsigned size) {
    if (!size || size > 127) { fail(r, "ImportError", "invalid module name"); return none; }
    Value key = string(r, name, size); if (r->failed) return none;
    int cached = dict_index(r, r->modules.object, key);
    if (cached >= 0) {
        Value v = r->modules.object->items[cached];
        if (v.type != V_MODULE) { fail(r, "ImportError", "sys.modules entry is not a module"); return none; }
        return v;
    }
    unsigned dot = size;
    for (unsigned i = 0; i < size; i++) if (name[i] == '.') dot = i;
    Value parent = none;
    if (dot < size) {
        if (!dot || dot + 1 == size) { fail(r, "ImportError", "invalid module name"); return none; }
        parent = import_module(r, name, dot); if (r->failed) return none;
        cached = dict_index(r, r->modules.object, key);
        if (cached >= 0) return r->modules.object->items[cached];
    }
    const struct PyServices* s = services(r);
    if (!s || !s->read_file) { fail(r, "ModuleNotFoundError", "module loader is unavailable"); return none; }
    Value sys = dict_get(r, r->modules, string(r, "sys", 3), 0);
    if (r->failed) return none;
    if (sys.type == V_MODULE) {
        Binding* path_binding = find(sys.object->closure, "path", 4);
        if (path_binding) r->path = path_binding->value;
    }
    if (r->path.type != V_LIST) { fail(r, "ImportError", "sys.path must be a list"); return none; }
    Value module = none; int found = 0;
    for (unsigned i = 0; i < r->path.object->length && !r->failed && !found; i++) {
        const char* directory; if (!c_text(r, r->path.object->items[i], &directory)) break;
        char candidate[512], path[512]; unsigned at = 0;
        while (directory[at] && at < sizeof(candidate) - 1) { candidate[at] = directory[at]; at++; }
        if (at + size + 16 >= sizeof(candidate)) { fail(r, "ImportError", "module path too long"); break; }
        if (!at || candidate[at - 1] != '/') candidate[at++] = '/';
        for (unsigned j = 0; j < size; j++) candidate[at++] = name[j] == '.' ? '/' : name[j];
        static const char* const suffix[] = {".PY", "/__init__.PY", ".LIB", ""};
        for (unsigned k = 0; k < 4 && !found && !r->failed; k++) {
            unsigned n = 0; do { candidate[at + n] = suffix[k][n]; } while (suffix[k][n++]);
            if (!path_resolve(r, candidate, path)) break;
            if (k < 2) {
                unsigned length = 0;
                if (s->read_file(r->host->context, path, 0, 0, &length)) continue;
                module = load_source_module(r, key, path, length); found = 1;
            } else if (k == 2) {
                if (!s->lib_open || !s->lib_export || !s->lib_close) continue;
                int handle = s->lib_open(r->host->context, path); if (handle <= 0) continue;
                int rejected = 0; module = load_native_module(r, key, path, handle, &rejected); found = 1;
            } else if (dot < size || (s->os_call && s->os_call(r->host->context, 5, path, 0) > 0)) {
                /* A directory without __init__.PY is a namespace package. */
                if (!s->os_call || s->os_call(r->host->context, 5, path, 0) <= 0) continue;
                module = module_new(r, key.object->text, 0);
                module_value(r, module, "__path__", string(r, path, py_length(path)));
                found = 1;
            }
        }
    }
    if (!found) {
        if (!r->failed) fail(r, "ModuleNotFoundError", "module not found beside script or in SDPython MODULES");
        return none;
    }
    if (!r->failed && parent.type == V_MODULE)
        set(r, parent.object->closure, name + dot + 1, size - dot - 1, module);
    return module;
}static Value native_call(Runtime* r, Value function, Value* args, unsigned count) {
    struct SdpyValue values[PY_ARGS_MAX] = {{0}}, result = {0}; const char* error = 0;
    for (unsigned i = 0; i < count; i++) {
        Value a = args[i];
        values[i].type = a.type == V_NONE ? SDPY_NONE : a.type == V_INT ? SDPY_INT : a.type == V_BOOL ? SDPY_BOOL : a.type == V_FLOAT ? SDPY_FLOAT : a.type == V_STRING ? SDPY_STRING : a.type == V_BYTES ? SDPY_BYTES : 999;
        if (values[i].type == 999) { fail(r, "TypeError", "native ABI supports None, numbers, strings and bytes"); return none; }
        values[i].integer = a.number; values[i].floating = a.real;
        if (text_value(a)) { values[i].data = a.object->text; values[i].size = a.object->length; }
    }
    const struct SdpyExport* ex = function.object->native;
    if (ex->call(count, values, &result, &error)) {
        Value message = string(r, error ? error : "native module call failed", py_length(error ? error : "native module call failed"));
        if (!r->failed) fail(r, "RuntimeError", message.object->text);
        return none;
    }
    if (result.type == SDPY_NONE) return none;
    if (result.type == SDPY_INT) return integer(result.integer);
    if (result.type == SDPY_BOOL) return boolean(result.integer);
    if (result.type == SDPY_FLOAT) return floating(result.floating);
    if ((result.type == SDPY_STRING || result.type == SDPY_BYTES) && result.size < PY_MEMORY_MAX && (result.data || !result.size)) {
        Value v = string(r, result.data, result.size); if (!r->failed && result.type == SDPY_BYTES) v.type = V_BYTES; return v;
    }
    fail(r, "RuntimeError", "invalid native result"); return none;
}
void py_cleanup(Runtime* r) {
    py_tk_close(r);
    py_pg_cleanup(r);
    const struct PyServices* s = services(r); if (!s) return;
    if (s->serial) while (r->serial_count) s->serial(r->host->context, PY_SERIAL_CLOSE, r->serial_handles[--r->serial_count], 0, 0, 0, 0);
    if (r->socket_open && s->tcp) { unsigned n = 0; s->tcp(r->host->context, 3, 0, 0, 0, 0, &n, 0); }
    if (s->lib_close) while (r->handle_count) s->lib_close(r->host->context, r->handles[--r->handle_count]);
}
