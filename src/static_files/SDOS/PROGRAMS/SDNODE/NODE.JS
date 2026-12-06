// SDNode's synchronous host bindings are deliberately separate from module code.
(() => {
    'use strict';
    const host = globalThis.__sdos;
    const unsupported = name => { const e = new Error(name + ' is not implemented in SDNode'); e.code = 'ERR_SDOS_NOT_IMPLEMENTED'; throw e; };
    const fail = (code, message) => { const e = new Error(message); e.code = code; throw e; };
    let cwd = '/';
    const path = {
        sep: '/', delimiter: ':',
        isAbsolute: p => String(p).startsWith('/'),
        normalize(p) {
            if (typeof p !== 'string') throw new TypeError('path must be a string');
            const parts = [];
            for (const part of p.split('/')) {
                if (!part || part === '.') continue;
                if (part === '..' && parts.length && parts[parts.length - 1] !== '..') parts.pop();
                else if (part !== '..' || !p.startsWith('/')) parts.push(part);
            }
            return (p.startsWith('/') ? '/' : '') + parts.join('/') || '.';
        },
        join(...parts) { return path.normalize(parts.filter(p => p !== '').join('/')); },
        resolve(...parts) {
            let result = cwd;
            for (const part of parts) { if (typeof part !== 'string') throw new TypeError('path must be a string'); result = part.startsWith('/') ? part : result + '/' + part; }
            return path.normalize(result);
        },
        dirname(p) { p = path.normalize(p); const n = p.lastIndexOf('/'); return n < 0 ? '.' : n === 0 ? '/' : p.slice(0, n); },
        basename(p, suffix) { p = path.normalize(p); let name = p.slice(p.lastIndexOf('/') + 1); if (suffix && name.endsWith(suffix)) name = name.slice(0, -suffix.length); return name; },
        extname(p) { const b = path.basename(p), i = b.lastIndexOf('.'); return i <= 0 ? '' : b.slice(i); }
    };
    path.posix = path;

    function encoding(enc) {
        enc = String(enc || 'utf8').toLowerCase().replace('-', '');
        if (!['utf8', 'hex', 'latin1', 'binary', 'ascii'].includes(enc)) unsupported('encoding ' + enc);
        return enc;
    }
    class Buffer extends Uint8Array {
        static from(value, enc, length) {
            if (typeof value === 'number') throw new TypeError('Buffer.from does not accept a number');
            if (typeof value === 'string') {
                enc = encoding(enc);
                if (enc === 'utf8') return new Buffer(host.encode(value));
                if (enc === 'hex') {
                    const out = [];
                    for (let i = 0; i + 1 < value.length; i += 2) { const b = value.slice(i, i + 2); if (!/^[0-9a-f]{2}$/i.test(b)) break; out.push(parseInt(b, 16)); }
                    return new Buffer(out);
                }
                return new Buffer(Array.from(value, c => c.charCodeAt(0) & 255));
            }
            if (value instanceof ArrayBuffer) return new Buffer(value, enc || 0, length);
            if (value && value.type === 'Buffer' && Array.isArray(value.data)) return new Buffer(value.data);
            return new Buffer(value);
        }
        static alloc(size, fill = 0, enc) {
            if (!Number.isInteger(size) || size < 0) throw new RangeError('Invalid buffer size');
            const b = new Buffer(size);
            if (typeof fill === 'string') { const pattern = Buffer.from(fill, enc); for (let i = 0; pattern.length && i < size; i++) b[i] = pattern[i % pattern.length]; }
            else b.fill(fill);
            return b;
        }
        static allocUnsafe(size) { return Buffer.alloc(size); }
        static isBuffer(value) { return value instanceof Buffer; }
        static byteLength(value, enc) { return typeof value === 'string' ? Buffer.from(value, enc).length : value.byteLength; }
        static concat(list, total = list.reduce((n, b) => n + b.length, 0)) { const out = Buffer.alloc(total); let n = 0; for (const b of list) { const count = Math.min(b.length, total - n); if (count <= 0) break; out.set(b.subarray(0, count), n); n += count; } return out; }
        toString(enc, start = 0, end = this.length) {
            enc = encoding(enc); start = Math.max(0, Math.min(this.length, Math.trunc(start))); end = Math.max(start, Math.min(this.length, Math.trunc(end)));
            if (enc === 'utf8') return host.decode(this.buffer, this.byteOffset + start, end - start);
            let s = ''; for (let i = start; i < end; i++) s += enc === 'hex' ? this[i].toString(16).padStart(2, '0') : String.fromCharCode(this[i] & (enc === 'ascii' ? 127 : 255)); return s;
        }
        slice(start, end) { return this.subarray(start, end); }
        equals(other) { return this.length === other.length && this.every((n, i) => n === other[i]); }
        toJSON() { return { type: 'Buffer', data: Array.from(this) }; }
    }
    globalThis.Buffer = Buffer;
    class EventEmitter {
        constructor() { this._events = new Map(); }
        on(name, fn) { if (typeof fn !== 'function') throw new TypeError('listener must be a function'); const list = this._events.get(name) || []; list.push(fn); this._events.set(name, list); return this; }
        addListener(name, fn) { return this.on(name, fn); }
        once(name, fn) { const wrapper = (...args) => { this.off(name, wrapper); fn.apply(this, args); }; wrapper.listener = fn; return this.on(name, wrapper); }
        off(name, fn) { const list = this._events.get(name) || []; for (let i = list.length - 1; i >= 0; i--) if (list[i] === fn || list[i].listener === fn) { list.splice(i, 1); break; } if (!list.length) this._events.delete(name); return this; }
        removeListener(name, fn) { return this.off(name, fn); }
        removeAllListeners(name) { if (arguments.length) this._events.delete(name); else this._events.clear(); return this; }
        listeners(name) { return (this._events.get(name) || []).map(fn => fn.listener || fn); }
        listenerCount(name) { return (this._events.get(name) || []).length; }
        emit(name, ...args) { const list = (this._events.get(name) || []).slice(); if (!list.length && name === 'error') throw args[0] instanceof Error ? args[0] : new Error(String(args[0])); for (const fn of list) fn.apply(this, args); return list.length !== 0; }
    }
    EventEmitter.EventEmitter = EventEmitter;
    const inspect = value => {
        if (typeof value === 'string') return value;
        if (typeof value === 'bigint') return value + 'n';
        if (value instanceof Error) return value.stack || String(value);
        try { return JSON.stringify(value, (_, v) => typeof v === 'bigint' ? v + 'n' : v) ?? String(value); } catch (_) { return '[Circular]'; }
    };
    globalThis.console = {
        log: (...args) => host.print(args.map(inspect).join(' ') + '\n'),
        error: (...args) => host.print(args.map(inspect).join(' ') + '\n'),
        warn: (...args) => host.print(args.map(inspect).join(' ') + '\n'),
        dir: value => host.print(inspect(value) + '\n')
    };
    function splitArgs(text) {
        const result = []; let word = '', quote = '', started = false;
        for (let i = 0; i < text.length; i++) {
            const c = text[i];
            if (quote) { if (c === quote) quote = ''; else word += c; }
            else if (c === '"' || c === "'") { quote = c; started = true; }
            else if (/\s/.test(c)) { if (started) { result.push(word); word = ''; started = false; } }
            else { word += c; started = true; }
        }
        if (quote) throw new SyntaxError('Unclosed argument quote');
        if (started) result.push(word); return result;
    }
    const process = new EventEmitter();
    Object.assign(process, {
        platform: 'sdos', arch: host.arch, version: 'sdnode-0.1',
        versions: { sdnode: '0.1', quickjs: '2026-06-04' },
        argv: ['/SDOS/PROGRAMS/SDNODE/BIN/NODE.BIN', host.filename, ...splitArgs(host.arguments)],
        env: Object.create(null), exitCode: 0,
        cwd: () => cwd,
        chdir(p) { p = path.resolve(p); if (!host.stat(p)?.directory) fail('ENOTDIR', p); cwd = p; },
        exit: code => host.exit(code === undefined ? process.exitCode : code),
        stdout: { write: value => { host.print(String(value)); return true; } },
        stderr: { write: value => { host.print(String(value)); return true; } },
        nextTick: (fn, ...args) => queueMicrotask(() => fn(...args))
    });
    globalThis.process = process; globalThis.global = globalThis;
    globalThis.queueMicrotask = fn => Promise.resolve().then(fn);
    const timers = new Map(); let nextTimer = 1;
    function timer(fn, delay, repeat, args) {
        if (typeof fn !== 'function') throw new TypeError('timer callback must be a function');
        delay = Number(delay); if (!Number.isFinite(delay) || delay < 1 || delay > 2147483647) delay = 1;
        const id = nextTimer++; timers.set(id, { fn, args, deadline: host.now() + delay, repeat: repeat ? delay : 0 }); return id;
    }
    globalThis.setTimeout = (fn, delay, ...args) => timer(fn, delay, false, args);
    globalThis.setInterval = (fn, delay, ...args) => timer(fn, delay, true, args);
    globalThis.setImmediate = (fn, ...args) => timer(fn, 1, false, args);
    globalThis.clearTimeout = globalThis.clearInterval = globalThis.clearImmediate = id => timers.delete(id);
    globalThis.__sdos_tick = () => {
        host.poll(); const now = host.now();
        // One callback per turn lets the engine drain Promise jobs between timers.
        for (const [id, t] of timers) if (t.deadline <= now) { if (t.repeat) t.deadline = now + t.repeat; else timers.delete(id); t.fn(...t.args); break; }
        return timers.size !== 0;
    };
    const dataBuffer = (data, opts) => typeof data === 'string' ? Buffer.from(data, typeof opts === 'string' ? opts : opts?.encoding) : data;
    const write = (p, data, opts, append) => { const b = dataBuffer(data, opts); if (!(b instanceof Uint8Array)) throw new TypeError('Expected string or byte buffer'); host.write(path.resolve(p), b.buffer, b.byteOffset, b.byteLength, append); };
    const fs = {
        readFileSync(p, opts) { const b = Buffer.from(host.read(path.resolve(p))); const enc = typeof opts === 'string' ? opts : opts?.encoding; return enc ? b.toString(enc) : b; },
        writeFileSync(p, data, opts) { if (opts?.flag && opts.flag !== 'w') unsupported('writeFile flag ' + opts.flag); write(p, data, opts, false); },
        appendFileSync(p, data, opts) { write(p, data, opts, true); },
        existsSync(p) { try { return host.stat(path.resolve(p)) !== null; } catch (_) { return false; } },
        statSync(p) { const s = host.stat(path.resolve(p)); if (!s) fail('ENOENT', p); return { size: s.size, isDirectory: () => s.directory, isFile: () => !s.directory }; },
        readdirSync(p, opts) { const names = host.list(path.resolve(p)).filter(n => n !== '.' && n !== '..'); if (opts?.withFileTypes) return names.map(name => ({ name, ...fs.statSync(path.join(p, name)) })); return names; },
        mkdirSync(p, opts) { p = path.resolve(p); if (opts?.recursive) { if (fs.existsSync(p)) { if (!fs.statSync(p).isDirectory()) fail('ENOTDIR', p); return; } const parent = path.dirname(p); if (parent !== p) fs.mkdirSync(parent, opts); } host.mkdir(p); },
        rmdirSync(p) { host.rmdir(path.resolve(p)); },
        unlinkSync(p) { host.unlink(path.resolve(p)); },
        renameSync(a, b) { host.rename(path.resolve(a), path.resolve(b)); }
    };
    fs.promises = {};
    for (const name of ['readFile', 'writeFile', 'appendFile', 'stat', 'readdir', 'mkdir', 'rmdir', 'unlink', 'rename']) fs.promises[name] = async (...args) => fs[name + 'Sync'](...args);
    function assert(ok, message = 'Assertion failed') { if (!ok) fail('ERR_ASSERTION', message); }
    assert.ok = assert;
    assert.strictEqual = (actual, expected, message) => assert(Object.is(actual, expected), message || `Expected ${inspect(expected)}, received ${inspect(actual)}`);
    assert.notStrictEqual = (actual, expected, message) => assert(!Object.is(actual, expected), message);
    assert.throws = (fn, match) => { try { fn(); } catch (e) { if (match instanceof RegExp) assert(match.test(String(e))); else if (typeof match === 'function') assert(e instanceof match); return; } assert(false, 'Expected exception'); };
    assert.strict = assert;
    const builtins = {
        path, fs, 'fs/promises': fs.promises, events: EventEmitter, buffer: { Buffer }, process,
        assert, 'assert/strict': assert, console,
        timers: { setTimeout, clearTimeout, setInterval, clearInterval, setImmediate, clearImmediate },
        os: { platform: () => 'sdos', arch: () => host.arch, type: () => 'SDOS', EOL: '\n', homedir: () => '/', tmpdir: () => '/' }
    };
    const cache = Object.create(null);
    function findFile(p) { for (const file of [p, p + '.js', p + '.json']) { const s = host.stat(file); if (s && !s.directory) return file; } return null; }
    function findPath(p, seen = new Set()) {
        const file = findFile(p); if (file) return file;
        if (!host.stat(p)?.directory || seen.has(p)) return null; seen.add(p);
        if (host.stat(p + '/package.json')) { const pkg = JSON.parse(fs.readFileSync(p + '/package.json', 'utf8')); if (typeof pkg.main === 'string') { const main = findPath(path.resolve(p, pkg.main), seen); if (main) return main; } }
        return findFile(p + '/index');
    }
    function resolve(request, parent) {
        if (typeof request !== 'string' || !request) throw new TypeError('require expects a module name');
        const builtin = request.startsWith('node:') ? request.slice(5) : request;
        if (Object.hasOwn(builtins, builtin)) return builtin;
        if (request.startsWith('node:') || ['net', 'http', 'https', 'tls', 'crypto', 'stream', 'child_process', 'worker_threads', 'cluster', 'dgram', 'zlib'].includes(request)) unsupported('Node module ' + request);
        let found;
        if (request.startsWith('/') || request.startsWith('./') || request.startsWith('../')) found = findPath(path.resolve(path.dirname(parent), request));
        else {
            let dir = path.dirname(parent);
            for (;;) { found = findPath(path.join(dir, 'node_modules', request)); if (found || dir === '/') break; dir = path.dirname(dir); }
            found ||= findPath(path.join('/SDOS/PROGRAMS/SDNODE/MODULES', request));
        }
        if (!found) fail('MODULE_NOT_FOUND', `Cannot find module '${request}' from ${parent}`);
        if (!/\.(js|json)$/i.test(found)) unsupported('native or unknown module ' + found);
        return found;
    }
    function makeRequire(parent) {
        function require(request) { const id = resolve(request, parent); return Object.hasOwn(builtins, id) ? builtins[id] : load(id).exports; }
        require.resolve = request => resolve(request, parent); require.cache = cache;
        Object.defineProperty(require, 'main', { get: () => main }); return require;
    }
    function load(filename, source) {
        // FAT32 paths are case-insensitive; use the same cache key for aliases.
        const key = filename.toLowerCase(); if (cache[key]) return cache[key];
        const module = { id: filename, filename, exports: {}, loaded: false };
        if (!main) main = module;
        cache[key] = module;
        try {
            source ??= fs.readFileSync(filename, 'utf8'); source = source.replace(/^\uFEFF/, '').replace(/^#![^\n]*/, '');
            if (/\.json$/i.test(filename)) module.exports = JSON.parse(source);
            else { const run = new Function('exports', 'require', 'module', '__filename', '__dirname', source + '\n//# sourceURL=' + filename.replace(/[\r\n]/g, '') + '\n'); run.call(module.exports, module.exports, makeRequire(filename), module, filename, path.dirname(filename)); }
            module.loaded = true; return module;
        } catch (e) { delete cache[key]; throw e; }
    }
    let main;
    const filename = host.evalSource === null ? path.resolve(host.filename) : '/[eval].js';
    if (host.evalSource !== null) { globalThis.require = makeRequire(filename); globalThis.__filename = filename; globalThis.__dirname = '/'; }
    main = load(filename, host.evalSource === null ? undefined : host.evalSource);
})();
