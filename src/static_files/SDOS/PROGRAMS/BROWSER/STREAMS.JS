/* Bounded default streams, not byte/BYOB streams. Queue limits are 1024 chunks
   and 32 MiB of visible string/BufferSource storage (arbitrary objects count as
   one chunk). No native I/O is invented. Install before NETWORK, then delete
   __installStreams. Response is optional in workers. Keep the return private;
   call initResponse(this) at the end of the lexical Response constructor. */
globalThis.__installStreams = function (bindings) {
  'use strict';
  bindings = bindings === undefined ? {} : bindings;
  const {Response, TextEncoder, TextDecoder} = bindings;
  const readers = new WeakMap(), readables = new WeakMap(), rcontrollers = new WeakMap();
  const writers = new WeakMap(), writables = new WeakMap(), wcontrollers = new WeakMap();
  const transforms = new WeakMap(), tcontrollers = new WeakMap(), responses = new WeakMap();
  const secret = {}, maxCount = 1024, maxBytes = 32 * 1024 * 1024, U8 = Uint8Array;
  const abLength = Function.prototype.call.bind(Object.getOwnPropertyDescriptor(ArrayBuffer.prototype, 'byteLength').get);
  const typed = Object.getPrototypeOf(U8.prototype);
  const get = key => Function.prototype.call.bind(Object.getOwnPropertyDescriptor(typed, key).get);
  const viewBuffer = get('buffer'), viewOffset = get('byteOffset'), viewLength = get('byteLength'), viewName = get(Symbol.toStringTag);
  const view = (obj, key) => Function.prototype.call.bind(Object.getOwnPropertyDescriptor(obj, key).get);
  const dvBuffer = view(DataView.prototype, 'buffer'), dvOffset = view(DataView.prototype, 'byteOffset'), dvLength = view(DataView.prototype, 'byteLength');
  function deferred() {
    let resolve, reject;
    const promise = new Promise((a, b) => { resolve = a; reject = b; });
    // Internally owned ready/closed promises may reject before a caller reads them.
    promise.catch(() => {});
    const result = {promise, pending: true,
      resolve(value) { if (result.pending) { result.pending = false; resolve(value); } },
      reject(reason) { if (result.pending) { result.pending = false; reject(reason); } }};
    return result;
  }
  function record(map, value) { const data = map.get(value); if (!data) throw new TypeError('Illegal invocation'); return data; }
  function unsupported(message) { const e = new Error(message); e.name = 'NotSupportedError'; return e; }
  function object(value, label) {
    if (value === null || (typeof value !== 'object' && typeof value !== 'function')) throw new TypeError(label + ' must be an object');
    return value;
  }
  function method(value, name) {
    const fn = value[name];
    if (fn !== undefined && typeof fn !== 'function') throw new TypeError(name + ' must be a function');
    return fn;
  }
  function invoke(fn, receiver, ...args) {
    try { return Promise.resolve(fn ? fn.apply(receiver, args) : undefined); }
    catch (e) { return Promise.reject(e); }
  }
  function strategy(value = {}, fallback = 1) {
    object(value, 'Strategy');
    const hwm = value.highWaterMark === undefined ? fallback : Number(value.highWaterMark);
    if (!Number.isFinite(hwm) || hwm < 0) throw new RangeError('Invalid highWaterMark');
    const size = method(value, 'size') || (() => 1);
    return {hwm, size};
  }
  function memorySize(chunk) {
    if (typeof chunk === 'string') return chunk.length * 2;
    if (ArrayBuffer.isView(chunk)) return viewName(chunk) === undefined ? dvLength(chunk) : viewLength(chunk);
    try { return abLength(chunk); } catch (_) { return 0; }
  }
  function entry(s, value) {
    const bytes = memorySize(value), size = Number(s.size(value));
    if (!Number.isFinite(size) || size < 0) throw new RangeError('Invalid chunk size');
    if (s.queue.length >= maxCount || bytes > maxBytes - s.bytes) throw new RangeError('Stream queue limit');
    return {value, size, bytes};
  }
  function clearQueue(s) { s.queue.length = 0; s.total = 0; s.bytes = 0; }
  function shift(s) { const item = s.queue.shift(); s.total = Math.max(0, s.total - item.size); s.bytes -= item.bytes; return item; }
  function closeReadable(s) {
    if (s.state !== 'readable') return;
    s.state = 'closed';
    if (s.reader) {
      const r = readers.get(s.reader);
      for (const request of r.requests.splice(0)) request.resolve({value: undefined, done: true});
      r.closed.resolve();
    }
  }
  function errorReadable(s, reason) {
    if (s.state !== 'readable') return;
    clearQueue(s); s.state = 'errored'; s.error = reason;
    if (s.reader) {
      const r = readers.get(s.reader);
      for (const request of r.requests.splice(0)) request.reject(reason);
      r.closed.reject(reason);
    }
  }
  function pull(s) {
    if (!s.started || s.state !== 'readable' || s.closeRequested) return;
    if (!(s.reader && readers.get(s.reader).requests.length) && s.hwm - s.total <= 0) return;
    if (s.pulling) { s.pullAgain = true; return; }
    s.pulling = true;
    invoke(s.pull, s.source, s.controller).then(() => {
      s.pulling = false;
      if (s.pullAgain) { s.pullAgain = false; pull(s); }
    }, e => { s.pulling = false; errorReadable(s, e); });
  }
  function cancelReadable(s, reason) {
    s.disturbed = true;
    if (s.state === 'closed') return Promise.resolve();
    if (s.state === 'errored') return Promise.reject(s.error);
    clearQueue(s); closeReadable(s);
    return invoke(s.cancel, s.source, reason).then(() => undefined);
  }
  class ReadableStreamDefaultController {
    constructor(token, s) { if (token !== secret) throw new TypeError('Illegal constructor'); rcontrollers.set(this, s); }
    get desiredSize() { const s = record(rcontrollers, this); return s.state === 'errored' ? null : s.state === 'closed' ? 0 : s.hwm - s.total; }
    enqueue(chunk) {
      const s = record(rcontrollers, this);
      if (s.state !== 'readable' || s.closeRequested) throw new TypeError('Stream is not open');
      try {
        if (memorySize(chunk) > maxBytes) throw new RangeError('Stream chunk limit');
        const r = s.reader && readers.get(s.reader);
        if (r && r.requests.length) r.requests.shift().resolve({value: chunk, done: false});
        else { const item = entry(s, chunk); s.queue.push(item); s.total += item.size; s.bytes += item.bytes; }
      } catch (e) { errorReadable(s, e); throw e; }
      pull(s);
    }
    close() {
      const s = record(rcontrollers, this);
      if (s.state !== 'readable' || s.closeRequested) throw new TypeError('Stream is not open');
      s.closeRequested = true; if (!s.queue.length) closeReadable(s);
    }
    error(reason) { errorReadable(record(rcontrollers, this), reason); }
  }
  class ReadableStreamDefaultReader {
    constructor(stream) {
      const s = record(readables, stream);
      if (s.reader) throw new TypeError('ReadableStream is locked');
      const r = {stream, s, requests: [], closed: deferred()}; readers.set(this, r); s.reader = this;
      if (s.state === 'closed') r.closed.resolve(); else if (s.state === 'errored') r.closed.reject(s.error);
    }
    get closed() { return record(readers, this).closed.promise; }
    async read() {
      const r = record(readers, this), s = r.s;
      if (!r.stream) throw new TypeError('Reader is released');
      s.disturbed = true;
      if (s.state === 'closed') return {value: undefined, done: true};
      if (s.state === 'errored') throw s.error;
      if (s.queue.length) {
        const chunk = shift(s).value;
        if (!s.queue.length && s.closeRequested) closeReadable(s); else pull(s);
        return {value: chunk, done: false};
      }
      if (r.requests.length >= maxCount) throw new RangeError('Pending read limit');
      const request = deferred(); r.requests.push(request); pull(s); return request.promise;
    }
    async cancel(reason) { const r = record(readers, this); if (!r.stream) throw new TypeError('Reader is released'); return cancelReadable(r.s, reason); }
    releaseLock() {
      const r = record(readers, this); if (!r.stream) return;
      const e = new TypeError('Reader is released');
      r.closed.reject(e); r.closed = deferred(); r.closed.reject(e);
      for (const request of r.requests.splice(0)) request.reject(e);
      r.s.reader = null; r.stream = null;
    }
  }
  class ReadableStream {
    constructor(source = {}, options = {}) {
      object(source, 'Source');
      if (source.type !== undefined || source.autoAllocateChunkSize !== undefined) throw unsupported('Byte streams/BYOB are not implemented');
      const start = method(source, 'start'), s = {...strategy(options), source, pull: method(source, 'pull'), cancel: method(source, 'cancel'),
        state: 'readable', error: undefined, queue: [], total: 0, bytes: 0, reader: null, started: false,
        pulling: false, pullAgain: false, closeRequested: false, disturbed: false};
      readables.set(this, s); s.controller = new ReadableStreamDefaultController(secret, s);
      const result = start ? start.call(source, s.controller) : undefined;
      Promise.resolve(result).then(() => { s.started = true; pull(s); }, e => errorReadable(s, e));
    }
    get locked() { return !!record(readables, this).reader; }
    getReader(options = {}) {
      options = options == null ? {} : Object(options);
      if (options.mode === 'byob') throw unsupported('BYOB readers are not implemented');
      if (options.mode !== undefined) throw new TypeError('Invalid reader mode');
      return new ReadableStreamDefaultReader(this);
    }
    async cancel(reason) { const s = record(readables, this); if (s.reader) throw new TypeError('ReadableStream is locked'); return cancelReadable(s, reason); }
    tee() { return tee(this); }
    pipeTo(destination, options = {}) { return pipeTo(this, destination, options); }
    pipeThrough(pair, options = {}) {
      record(readables, this); object(pair, 'Transform pair'); record(readables, pair.readable); record(writables, pair.writable);
      pipeOptions(options);
      if (this.locked || pair.writable.locked) throw new TypeError('Stream is locked');
      pipeTo(this, pair.writable, options).catch(() => {}); return pair.readable;
    }
    values(options = {}) {
      const preventCancel = !!options.preventCancel, reader = this.getReader();
      let done = false, chain = Promise.resolve();
      const run = fn => { const result = chain.then(fn); chain = result.catch(() => {}); return result; };
      return {
        next: () => run(async () => {
          if (done) return {value: undefined, done: true};
          try { const value = await reader.read(); if (value.done) { done = true; reader.releaseLock(); } return value; }
          catch (e) { done = true; reader.releaseLock(); throw e; }
        }),
        return: value => run(async () => {
          if (!done) { done = true; try { if (!preventCancel) await reader.cancel(value); } finally { reader.releaseLock(); } }
          return {value, done: true};
        }),
        [Symbol.asyncIterator]() { return this; }
      };
    }
    [Symbol.asyncIterator]() { return this.values(); }
    get [Symbol.toStringTag]() { return 'ReadableStream'; }
  }
  function tee(stream) {
    const reader = stream.getReader(), controllers = [], canceled = [false, false], reasons = [], cancellation = deferred();
    let reading = null, finished = false;
    // tee owns the original reader permanently, including after both branches end.
    const release = () => { finished = true; };
    const fail = error => { for (let i = 0; i < 2; i++) if (!canceled[i]) controllers[i].error(error); cancellation.resolve(); release(); };
    const read = () => {
      if (finished) return;
      if (reading) return reading;
      reading = reader.read().then(result => {
        if (finished) return;
        if (result.done) {
          for (let i = 0; i < 2; i++) if (!canceled[i]) controllers[i].close();
          cancellation.resolve(); release(); return;
        }
        try { for (let i = 0; i < 2; i++) if (!canceled[i]) controllers[i].enqueue(result.value); }
        catch (e) { reader.cancel(e).catch(() => {}); fail(e); }
      }, fail).then(() => { reading = null; });
      return reading;
    };
    const branches = [0, 1].map(index => new ReadableStream({
      start(controller) { controllers[index] = controller; }, pull: read,
      cancel(reason) {
        canceled[index] = true; reasons[index] = reason;
        if (canceled[0] && canceled[1] && !finished) {
          reader.cancel(reasons.slice()).then(cancellation.resolve, cancellation.reject); release();
        }
        return cancellation.promise;
      }
    }));
    return branches;
  }

  function ready(s) {
    const w = s.writer && writers.get(s.writer); if (!w) return;
    const pressure = s.state === 'writable' && !s.closing && s.hwm - s.total <= 0;
    if (pressure && !w.pressure) w.ready = deferred();
    if (!pressure && s.state === 'writable') w.ready.resolve();
    w.pressure = pressure;
  }
  function finishError(s) {
    if (s.state !== 'erroring' || s.inFlight || !s.started) return;
    s.state = 'errored';
    for (const item of s.queue) item.request.reject(s.error);
    clearQueue(s);
    const w = s.writer && writers.get(s.writer), abort = s.abortRequest;
    const ended = () => { if (w) w.closed.reject(s.error); };
    if (abort && !abort.alreadyErroring) invoke(s.abort, s.sink, abort.reason).then(() => { abort.request.resolve(); ended(); }, e => { abort.request.reject(e); ended(); });
    else { if (abort) abort.request.reject(s.error); ended(); }
  }
  function errorWritable(s, reason) {
    if (s.state !== 'writable') return;
    s.state = 'erroring'; s.error = reason;
    if (s.writer) {
      const w = writers.get(s.writer);
      if (!w.ready.pending) w.ready = deferred();
      w.ready.reject(reason);
    }
    finishError(s);
  }
  function advance(s) {
    if (!s.started || s.inFlight) return;
    if (s.state === 'erroring') { finishError(s); return; }
    if (s.state !== 'writable' || !s.queue.length) return;
    const item = s.queue[0]; s.inFlight = item;
    const action = item.close ? invoke(s.close, s.sink) : invoke(s.write, s.sink, item.value, s.controller);
    action.then(() => {
      s.inFlight = null; shift(s); item.request.resolve();
      if (item.close) {
        s.state = 'closed'; if (s.abortRequest) s.abortRequest.request.resolve();
        if (s.writer) { const w = writers.get(s.writer); w.ready.resolve(); w.closed.resolve(); }
      } else { ready(s); advance(s); }
    }, e => {
      s.inFlight = null; shift(s); item.request.reject(e);
      if (s.state === 'writable') errorWritable(s, e); else finishError(s);
    });
  }
  function abortWritable(s, reason) {
    if (s.state === 'closed' || s.state === 'errored') return Promise.resolve();
    if (s.abortRequest) return s.abortRequest.request.promise;
    const alreadyErroring = s.state === 'erroring', request = deferred();
    s.abortRequest = {reason, request, alreadyErroring};
    if (alreadyErroring) finishError(s); else errorWritable(s, reason);
    return request.promise;
  }
  function closeWritable(s) {
    if (s.state !== 'writable') return Promise.reject(s.state === 'closed' ? new TypeError('Stream is closed') : s.error);
    if (s.closing) return Promise.reject(new TypeError('Close already requested'));
    s.closing = true;
    const request = deferred(); s.queue.push({close: true, request, size: 0, bytes: 0}); ready(s); advance(s); return request.promise;
  }
  class WritableStreamDefaultController {
    constructor(token, s) { if (token !== secret) throw new TypeError('Illegal constructor'); wcontrollers.set(this, s); }
    error(reason) { errorWritable(record(wcontrollers, this), reason); }
  }
  class WritableStreamDefaultWriter {
    constructor(stream) {
      const s = record(writables, stream); if (s.writer) throw new TypeError('WritableStream is locked');
      const w = {stream, s, ready: deferred(), closed: deferred(), pressure: false}; writers.set(this, w); s.writer = this;
      if (s.state === 'closed') { w.ready.resolve(); w.closed.resolve(); }
      else if (s.state !== 'writable') { w.ready.reject(s.error); if (s.state === 'errored') w.closed.reject(s.error); }
      else ready(s);
    }
    get ready() { return record(writers, this).ready.promise; }
    get closed() { return record(writers, this).closed.promise; }
    get desiredSize() {
      const w = record(writers, this); if (!w.stream) throw new TypeError('Writer is released');
      return w.s.state === 'closed' ? 0 : w.s.state === 'writable' ? w.s.hwm - w.s.total : null;
    }
    async write(chunk) {
      const w = record(writers, this), s = w.s;
      if (!w.stream) throw new TypeError('Writer is released');
      if (s.state !== 'writable') throw s.state === 'closed' ? new TypeError('Stream is closed') : s.error;
      if (s.closing) throw new TypeError('Stream is closing');
      let item; try { item = entry(s, chunk); } catch (e) { errorWritable(s, e); throw e; }
      if (!w.stream || s.writer !== this) throw new TypeError('Writer is released');
      if (s.state !== 'writable' || s.closing) throw s.error || new TypeError('Stream is closing');
      item.request = deferred(); s.queue.push(item); s.total += item.size; s.bytes += item.bytes;
      ready(s); advance(s); return item.request.promise;
    }
    async close() { const w = record(writers, this); if (!w.stream) throw new TypeError('Writer is released'); return closeWritable(w.s); }
    async abort(reason) { const w = record(writers, this); if (!w.stream) throw new TypeError('Writer is released'); return abortWritable(w.s, reason); }
    releaseLock() {
      const w = record(writers, this); if (!w.stream) return;
      const e = new TypeError('Writer is released');
      w.ready.reject(e); w.closed.reject(e); w.ready = deferred(); w.closed = deferred(); w.ready.reject(e); w.closed.reject(e);
      w.s.writer = null; w.stream = null;
    }
  }
  class WritableStream {
    constructor(sink = {}, options = {}) {
      object(sink, 'Sink'); if (sink.type !== undefined) throw unsupported('Typed writable sinks are not supported');
      const start = method(sink, 'start'), s = {...strategy(options), sink, write: method(sink, 'write'), close: method(sink, 'close'), abort: method(sink, 'abort'),
        state: 'writable', error: undefined, queue: [], total: 0, bytes: 0, writer: null, started: false, inFlight: null, closing: false, abortRequest: null};
      writables.set(this, s); s.controller = new WritableStreamDefaultController(secret, s);
      const result = start ? start.call(sink, s.controller) : undefined;
      Promise.resolve(result).then(() => { s.started = true; advance(s); }, e => { s.started = true; errorWritable(s, e); finishError(s); });
    }
    get locked() { return !!record(writables, this).writer; }
    getWriter() { return new WritableStreamDefaultWriter(this); }
    async abort(reason) { const s = record(writables, this); if (s.writer) throw new TypeError('WritableStream is locked'); return abortWritable(s, reason); }
    async close() { const s = record(writables, this); if (s.writer) throw new TypeError('WritableStream is locked'); return closeWritable(s); }
    get [Symbol.toStringTag]() { return 'WritableStream'; }
  }
  function pipeOptions(options) {
    options = options == null ? {} : Object(options);
    const signal = options.signal;
    if (signal !== undefined && (!signal || typeof signal.aborted !== 'boolean' ||
      typeof signal.addEventListener !== 'function' || typeof signal.removeEventListener !== 'function'))
      throw unsupported('pipeTo signal must support abort events');
    return {preventClose: !!options.preventClose, preventAbort: !!options.preventAbort, preventCancel: !!options.preventCancel, signal};
  }
  async function pipeTo(source, destination, options) {
    record(readables, source); record(writables, destination); const opts = pipeOptions(options);
    if (source.locked || destination.locked) throw new TypeError('Stream is locked');
    const reader = source.getReader(), writer = destination.getWriter(), failure = deferred(), sourceEnd = deferred();
    let fault = null, finished = false, closing = false;
    const fail = (kind, reason) => { if (!finished && !fault) { fault = {kind, reason}; failure.reject(reason); } };
    const aborted = () => { const e = new Error('Pipe aborted'); e.name = 'AbortError'; fail('signal', opts.signal.reason === undefined ? e : opts.signal.reason); };
    reader.closed.then(sourceEnd.resolve, e => fail('source', e));
    writer.closed.then(() => { if (!closing) fail('destination', new TypeError('Destination closed early')); }, e => fail('destination', e));
    const race = (promise, kind) => Promise.race([promise.catch(e => { fail(kind, e); throw e; }), failure.promise]);
    try {
      if (opts.signal) { opts.signal.addEventListener('abort', aborted); if (opts.signal.aborted) aborted(); }
      for (;;) {
        const ended = await race(Promise.race([writer.ready.then(() => false), sourceEnd.promise.then(() => true)]), 'destination');
        if (ended) { if (!opts.preventClose) { closing = true; await race(writer.close(), 'destination'); } break; }
        const next = await race(reader.read(), 'source');
        if (next.done) { if (!opts.preventClose) { closing = true; await race(writer.close(), 'destination'); } break; }
        await race(writer.write(next.value), 'destination');
      }
    } catch (e) {
      const kind = fault ? fault.kind : 'source', reason = fault ? fault.reason : e, actions = [];
      finished = true;
      if ((kind === 'source' || kind === 'signal') && !opts.preventAbort) actions.push(writer.abort(reason));
      if ((kind === 'destination' || kind === 'signal') && !opts.preventCancel) actions.push(reader.cancel(reason));
      await Promise.all(actions); throw reason;
    } finally {
      finished = true; if (opts.signal) opts.signal.removeEventListener('abort', aborted);
      reader.releaseLock(); writer.releaseLock();
    }
  }
  function pressure(t, value) {
    if (t.pressure === value) return;
    t.pressure = value; t.changed.resolve(); t.changed = deferred();
  }
  function transformError(t, reason) {
    if (!t.failed) { t.failed = true; t.error = reason; }
    errorReadable(readables.get(t.readable), reason); errorWritable(writables.get(t.writable), reason); pressure(t, false);
  }
  class TransformStreamDefaultController {
    constructor(token, t) { if (token !== secret) throw new TypeError('Illegal constructor'); tcontrollers.set(this, t); }
    get desiredSize() { return record(tcontrollers, this).readController.desiredSize; }
    enqueue(chunk) {
      const t = record(tcontrollers, this);
      try { t.readController.enqueue(chunk); } catch (e) { transformError(t, e); throw e; }
      if (t.readController.desiredSize <= 0) pressure(t, true);
    }
    error(reason) { transformError(record(tcontrollers, this), reason); }
    terminate() {
      const t = record(tcontrollers, this), e = new TypeError('Transform terminated');
      const s = readables.get(t.readable);
      if (s.state === 'readable' && !s.closeRequested) t.readController.close();
      t.failed = true; t.error = e; errorWritable(writables.get(t.writable), e); pressure(t, false);
    }
  }
  class TransformStream {
    constructor(transformer = {}, writableStrategy = {}, readableStrategy = {}) {
      object(transformer, 'Transformer');
      if (transformer.readableType !== undefined || transformer.writableType !== undefined) throw unsupported('Typed transforms are not implemented');
      const start = method(transformer, 'start'), transform = method(transformer, 'transform'), flush = method(transformer, 'flush');
      const started = deferred(), t = {pressure: true, changed: deferred(), failed: false, error: undefined};
      transforms.set(this, t); t.controller = new TransformStreamDefaultController(secret, t);
      const rStrategy = strategy(readableStrategy, 0);
      t.readable = new ReadableStream({
        start(c) { t.readController = c; return started.promise; },
        pull() { pressure(t, false); return t.changed.promise; },
        cancel(reason) { transformError(t, reason); }
      }, {highWaterMark: rStrategy.hwm, size: rStrategy.size});
      t.writable = new WritableStream({
        start() { return started.promise; },
        async write(chunk) {
          if (t.pressure) await t.changed.promise;
          if (t.failed) throw t.error;
          try { if (transform) await transform.call(transformer, chunk, t.controller); else t.controller.enqueue(chunk); }
          catch (e) { transformError(t, e); throw e; }
        },
        async close() {
          try { if (flush) await flush.call(transformer, t.controller); if (t.failed) throw t.error; t.readController.close(); }
          catch (e) { transformError(t, e); throw e; }
        },
        abort(reason) { transformError(t, reason); }
      }, writableStrategy);
      const result = start ? start.call(transformer, t.controller) : undefined;
      Promise.resolve(result).then(started.resolve, e => { transformError(t, e); started.reject(e); });
    }
    get readable() { return record(transforms, this).readable; }
    get writable() { return record(transforms, this).writable; }
    get [Symbol.toStringTag]() { return 'TransformStream'; }
  }
  const counts = new WeakMap(), lengths = new WeakMap();
  const countSize = () => 1, byteSize = chunk => chunk.byteLength;
  class CountQueuingStrategy {
    constructor(options) { object(options, 'Options'); if (options.highWaterMark === undefined) throw new TypeError('Missing highWaterMark'); counts.set(this, Number(options.highWaterMark)); }
    get highWaterMark() { if (!counts.has(this)) throw new TypeError('Illegal invocation'); return counts.get(this); }
    get size() { if (!counts.has(this)) throw new TypeError('Illegal invocation'); return countSize; }
  }
  class ByteLengthQueuingStrategy {
    constructor(options) { object(options, 'Options'); if (options.highWaterMark === undefined) throw new TypeError('Missing highWaterMark'); lengths.set(this, Number(options.highWaterMark)); }
    get highWaterMark() { if (!lengths.has(this)) throw new TypeError('Illegal invocation'); return lengths.get(this); }
    get size() { if (!lengths.has(this)) throw new TypeError('Illegal invocation'); return byteSize; }
  }
  function isDisturbed(stream) { return record(readables, stream).disturbed; }
  function copyBuffer(value) {
    let buffer = value, offset = 0, length;
    if (ArrayBuffer.isView(value)) {
      const dv = viewName(value) === undefined;
      buffer = dv ? dvBuffer(value) : viewBuffer(value); offset = dv ? dvOffset(value) : viewOffset(value); length = dv ? dvLength(value) : viewLength(value);
      abLength(buffer);
    } else length = abLength(buffer);
    if (length > maxBytes) throw new RangeError('Buffered body exceeds 32 MiB');
    return new U8(new U8(buffer, offset, length));
  }
  function bufferedReadable(read, cancel) {
    if (typeof read !== 'function' || (cancel !== undefined && typeof cancel !== 'function')) throw new TypeError('Invalid buffered reader');
    let bytes, offset = 0, canceled = false;
    return new ReadableStream({
      async pull(controller) {
        if (!bytes) { const buffer = await read(); if (canceled) return; bytes = copyBuffer(buffer); }
        if (canceled) return;
        if (offset < bytes.length) { const end = Math.min(offset + 65536, bytes.length); controller.enqueue(bytes.slice(offset, end)); offset = end; }
        if (offset === bytes.length) { controller.close(); bytes = null; }
      },
      cancel(reason) { canceled = true; bytes = null; return cancel && cancel(reason); }
    }, {highWaterMark: 0});
  }
  const encode = TextEncoder && new TextEncoder(), decode = TextDecoder && new TextDecoder();
  function initResponse(response) {
    if (!Response || !(response instanceof Response)) throw new TypeError('Invalid Response');
    if (responses.has(response)) return response;
    const body = response._body, r = {used: !!response.bodyUsed, stream: null};
    if (body != null) {
      if (readables.has(body)) r.stream = body;
      else if (typeof globalThis.Blob === 'function' && body instanceof globalThis.Blob)
        r.stream = bufferedReadable(() => body.arrayBuffer());
      else {
        const text = typeof body === 'string' ? body.replace(/[\uD800-\uDBFF][\uDC00-\uDFFF]|[\uD800-\uDFFF]/g, value => value.length === 2 ? value : '\uFFFD') : null;
        const bytes = text !== null ? (encode ? encode.encode(text) : (() => { throw unsupported('TextEncoder is required'); })()) : copyBuffer(body);
        if (bytes.length > maxBytes) throw new RangeError('Buffered body exceeds 32 MiB');
        r.stream = bufferedReadable(() => bytes.buffer);
      }
    }
    responses.set(response, r);
    Object.defineProperty(response, 'bodyUsed', {enumerable: true, configurable: true, get: () => r.used || !!(r.stream && isDisturbed(r.stream))});
    return response;
  }
  function responseRecord(response) { initResponse(response); return responses.get(response); }
  async function consume(response) {
    const r = responseRecord(response);
    if (r.used || (r.stream && (r.stream.locked || isDisturbed(r.stream)))) throw new TypeError('Body is already used or locked');
    if (!r.stream) return new ArrayBuffer(0);
    r.used = true;
    const reader = r.stream.getReader(), chunks = []; let length = 0;
    try {
      for (;;) {
        const next = await reader.read(); if (next.done) break;
        if (viewName(next.value) !== 'Uint8Array') throw new TypeError('Response stream chunks must be Uint8Array');
        const bytes = copyBuffer(next.value);
        if (bytes.length > maxBytes - length || chunks.length >= maxCount) throw new RangeError('Response body limit');
        chunks.push(bytes); length += bytes.length;
      }
      const bytes = new U8(length); let offset = 0;
      for (const chunk of chunks) { bytes.set(chunk, offset); offset += chunk.length; }
      return bytes.buffer;
    } catch (e) { try { await reader.cancel(e); } catch (_) {} throw e; }
    finally { reader.releaseLock(); }
  }
  if (Response) {
    Object.defineProperties(Response.prototype, {
      body: {configurable: true, enumerable: true, get() { return responseRecord(this).stream; }},
      arrayBuffer: {configurable: true, writable: true, value() { return consume(this); }},
      text: {configurable: true, writable: true, async value() {
        if (!decode) throw unsupported('TextDecoder is required');
        const text = decode.decode(await consume(this)); return text.charCodeAt(0) === 0xfeff ? text.slice(1) : text;
      }},
      json: {configurable: true, writable: true, async value() { return JSON.parse(await this.text()); }},
      blob: {configurable: true, writable: true, async value() {
        if (typeof globalThis.Blob !== 'function') throw unsupported('Blob is not installed');
        return new globalThis.Blob([await consume(this)], {type: this.headers.get('content-type') || ''});
      }},
      clone: {configurable: true, writable: true, value() {
        const r = responseRecord(this);
        if (r.used || (r.stream && (r.stream.locked || isDisturbed(r.stream)))) throw new TypeError('Body is already used or locked');
        let body = null;
        if (r.stream) { const branches = r.stream.tee(); r.stream = branches[0]; body = branches[1]; }
        const clone = new Response(body, this); initResponse(clone);
        if ('redirected' in this) clone.redirected = this.redirected;
        return clone;
      }}
    });
  }
  Object.assign(globalThis, {ReadableStream, ReadableStreamDefaultReader, ReadableStreamDefaultController,
    WritableStream, WritableStreamDefaultWriter, WritableStreamDefaultController,
    TransformStream, TransformStreamDefaultController, CountQueuingStrategy, ByteLengthQueuingStrategy});
  return Object.freeze({initResponse, bufferedReadable, isDisturbed});
};
