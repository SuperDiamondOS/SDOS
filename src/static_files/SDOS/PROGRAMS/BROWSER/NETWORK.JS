/* Install inside WEB's closure, then delete __installNetwork. No native hook is
   exposed. Returned objectURLInfo(url) gives a fresh {url,origin,type,size,bytes}
   snapshot, or null after revocation/for unknown URLs, for future Worker use.
   The optional objectURLInfo(url, maxBytes) bound is checked before copying.
   Fetch is buffered: XHR emits at most one download progress event. Abort and
   timeout suppress late results; they cannot cancel the native fetch transport.
   Bounds: Blob/response 32 MiB, object URLs 256 entries/64 MiB, body 1 MiB.
   Navigable HTML has a native 8 MiB/source, 256 entry/64 MiB page-wide mirror;
   revoked entries remain charged while a started iframe navigation pins them.
   XHR: async GET/POST/PUT, UTF-8 text/JSON, ArrayBuffer and Blob only. No
   upload events, XML/document, streaming or native transport cancellation.
   Existing FormData is text-only; file multipart uploads are not supported. */
globalThis.__installNetwork = function (bindings) {
  'use strict';
  const {native, call, fetch: hostFetch, Event, EventTarget,
    TextEncoder, TextDecoder, URL, Headers, Response, dispatchTrusted} = bindings;
  const U8 = Uint8Array, blobData = new WeakMap(), fileData = new WeakMap(), xhrData = new WeakMap();
  const urls = new Map(), maxBlob = 32 * 1024 * 1024, maxURLs = 64 * 1024 * 1024;
  // These stores and their byte arrays must never reach replaceable methods.
  const weakGet = Function.prototype.call.bind(WeakMap.prototype.get);
  const weakHas = Function.prototype.call.bind(WeakMap.prototype.has);
  const weakSet = Function.prototype.call.bind(WeakMap.prototype.set);
  const urlGet = Function.prototype.call.bind(Map.prototype.get, urls);
  const urlHas = Function.prototype.call.bind(Map.prototype.has, urls);
  const urlSet = Function.prototype.call.bind(Map.prototype.set, urls);
  const urlDelete = Function.prototype.call.bind(Map.prototype.delete, urls);
  const urlSize = Function.prototype.call.bind(Object.getOwnPropertyDescriptor(Map.prototype, 'size').get, urls);
  const toString = String, createObject = Object.create;
  const stringIndex = Function.prototype.call.bind(String.prototype.indexOf);
  const stringSlice = Function.prototype.call.bind(String.prototype.slice);
  let urlBytes = 0;
  const typed = Object.getPrototypeOf(U8.prototype);
  const getter = (p, key) => Function.prototype.call.bind(Object.getOwnPropertyDescriptor(p, key).get);
  const bufferLength = getter(ArrayBuffer.prototype, 'byteLength'), isView = ArrayBuffer.isView;
  const typedName = getter(typed, Symbol.toStringTag), typedBuffer = getter(typed, 'buffer');
  const typedOffset = getter(typed, 'byteOffset'), typedLength = getter(typed, 'byteLength');
  const dataBuffer = getter(DataView.prototype, 'buffer'), dataOffset = getter(DataView.prototype, 'byteOffset');
  const dataLength = getter(DataView.prototype, 'byteLength');
  const setBytes = Function.prototype.call.bind(U8.prototype.set);
  const dispatch = Function.prototype.call.bind(EventTarget.prototype.dispatchEvent);
  const schedule = globalThis.setTimeout.bind(globalThis), cancel = globalThis.clearTimeout.bind(globalThis);
  const now = globalThis.performance?.now ? globalThis.performance.now.bind(globalThis.performance) : Date.now;
  const DOMError = globalThis.DOMException;
  // Match WEB/native policy. All other token-valid names are allowed; the native
  // transport still enforces same-origin access and owns framing/identity fields.
  const forbiddenHeaders = new Set(['accept-charset', 'accept-encoding', 'access-control-request-headers',
    'access-control-request-method', 'connection', 'content-length', 'cookie', 'cookie2', 'date', 'dnt',
    'expect', 'host', 'keep-alive', 'origin', 'permissions-policy', 'referer', 'set-cookie', 'set-cookie2',
    'te', 'trailer', 'transfer-encoding', 'upgrade', 'user-agent', 'via', 'x-sdos-url',
    'x-http-method', 'x-http-method-override', 'x-method-override']);
  const hiddenHeaders = new Set(['set-cookie', 'set-cookie2', 'x-sdos-url']);
  const encoder = new TextEncoder(), decoder = new TextDecoder();
  const encode = encoder.encode.bind(encoder), decode = decoder.decode.bind(decoder);
  const uuid = globalThis.crypto?.randomUUID?.bind(globalThis.crypto);

  function error(name, message) {
    if (typeof DOMError === 'function') return new DOMError(message, name);
    const result = new Error(message); result.name = name;
    result.code = ({InvalidStateError: 11, NotSupportedError: 9, SecurityError: 18,
      SyntaxError: 12, QuotaExceededError: 22})[name] || 0;
    return result;
  }
  function string(value) {
    if (typeof value === 'symbol') throw new TypeError('Cannot convert Symbol to string');
    return toString(value);
  }
  function scalarString(value) {
    return string(value).replace(/[\uD800-\uDBFF][\uDC00-\uDFFF]|[\uD800-\uDFFF]/g,
      part => part.length === 2 ? part : '\uFFFD');
  }
  function utf8(bytes) {
    const text = decode(typedBuffer(copyBytes(bytes)));
    return text.charCodeAt(0) === 0xfeff ? text.slice(1) : text;
  }
  function record(map, value) {
    const result = weakGet(map, value);
    if (!result) throw new TypeError('Illegal invocation');
    return result;
  }
  function copyBytes(bytes, first = 0, length = typedLength(bytes) - first) {
    const copy = new U8(length);
    setBytes(copy, new U8(typedBuffer(bytes), typedOffset(bytes) + first, length), 0);
    return copy;
  }
  function copyBuffer(bytes) { return typedBuffer(copyBytes(bytes)); }
  function bufferSource(value, limit = maxBlob) {
    if (isView(value)) {
      const dv = typedName(value) === undefined;
      const buffer = dv ? dataBuffer(value) : typedBuffer(value);
      bufferLength(buffer); // Reject shared buffers and spoofed properties.
      const length = dv ? dataLength(value) : typedLength(value);
      if (length > limit) throw error('QuotaExceededError', 'BufferSource exceeds limit');
      return copyBytes(new U8(buffer, dv ? dataOffset(value) : typedOffset(value), length));
    }
    let length;
    try { length = bufferLength(value); } catch (_) { return null; }
    if (length > limit) throw error('QuotaExceededError', 'BufferSource exceeds limit');
    return copyBytes(new U8(value));
  }
  function mime(value = '') {
    const type = string(value);
    return /[^\x20-\x7e]/.test(type) ? '' : type.toLowerCase();
  }
  function integer(value) {
    const n = Number(value);
    return Number.isNaN(n) || n === 0 ? 0 : Math.trunc(n);
  }
  function makeBlob(bytes, type) {
    const blob = createObject(Blob.prototype);
    weakSet(blobData, blob, {bytes, type}); return blob;
  }
  class Blob {
    constructor(parts = [], options = {}) {
      if (parts === null || (typeof parts !== 'object' && typeof parts !== 'function') || typeof parts[Symbol.iterator] !== 'function')
        throw new TypeError('Blob parts must be an iterable object');
      options = options == null ? {} : Object(options);
      const type = mime(options.type), endings = options.endings === undefined ? 'transparent' : string(options.endings);
      if (endings !== 'transparent' && endings !== 'native') throw new TypeError('Invalid Blob endings');
      const chunks = createObject(null); let size = 0, count = 0;
      for (const part of parts) {
        let bytes = weakHas(blobData, part) ? weakGet(blobData, part).bytes : bufferSource(part, maxBlob - size);
        if (!bytes) {
          let text = scalarString(part);
          if (endings === 'native') text = text.replace(/\r\n|\r/g, '\n');
          bytes = bufferSource(encode(text), maxBlob - size);
          if (!bytes) throw new TypeError('Encoder did not return bytes');
        }
        const length = typedLength(bytes);
        if (length > maxBlob - size) throw error('QuotaExceededError', 'Blob exceeds 32 MiB');
        chunks[count++] = bytes; size += length;
      }
      const bytes = new U8(size); let offset = 0;
      for (let i = 0; i < count; i++) { const chunk = chunks[i]; setBytes(bytes, chunk, offset); offset += typedLength(chunk); }
      weakSet(blobData, this, {bytes, type});
    }
    get size() { return typedLength(record(blobData, this).bytes); }
    get type() { return record(blobData, this).type; }
    slice(start = 0, end = undefined, contentType = '') {
      const bytes = record(blobData, this).bytes, size = typedLength(bytes);
      const relative = value => value < 0 ? Math.max(size + value, 0) : Math.min(value, size);
      const first = relative(integer(start)), last = end === undefined ? size : relative(integer(end));
      return makeBlob(copyBytes(bytes, first, Math.max(last - first, 0)), mime(contentType));
    }
    async arrayBuffer() { return copyBuffer(record(blobData, this).bytes); }
    async text() { return utf8(record(blobData, this).bytes); }
    get [Symbol.toStringTag]() { return 'Blob'; }
  }
  class File extends Blob {
    constructor(parts, name, options = {}) {
      if (arguments.length < 2) throw new TypeError('File requires parts and name');
      options = options == null ? {} : Object(options);
      super(parts, options);
      const modified = options.lastModified === undefined ? Date.now() : Number(options.lastModified);
      weakSet(fileData, this, {name: scalarString(name), lastModified: Number.isFinite(modified) ? Math.trunc(modified) : 0});
    }
    get name() { return record(fileData, this).name; }
    get lastModified() { return record(fileData, this).lastModified; }
    get webkitRelativePath() { record(fileData, this); return ''; }
    get [Symbol.toStringTag]() { return 'File'; }
  }

  function baseURL() { return globalThis.document?.baseURI || globalThis.location?.href || 'about:blank'; }
  function origin() {
    if (typeof call !== 'function') throw error('NotSupportedError', 'Trusted frame origin hook is required');
    const value = call('frame-origin');
    if (value === 'null') return value;
    if (typeof value !== 'string' || !/^https?:\/\//.test(value) || new URL(value).origin !== value)
      throw new TypeError('Native frame origin is invalid');
    return value;
  }
  function objectKey(value) { const key = string(value), hash = stringIndex(key, '#'); return hash < 0 ? key : stringSlice(key, 0, hash); }
  function objectURLInfo(value, maxBytes = maxBlob) {
    if (typeof maxBytes !== 'number' || !(maxBytes >= 0 && maxBytes <= maxBlob) || maxBytes % 1)
      throw new TypeError('Invalid object URL snapshot limit');
    const entry = urlGet(objectKey(value));
    if (!entry) return null;
    const size = typedLength(entry.data.bytes);
    if (size > maxBytes) throw error('QuotaExceededError', 'Object URL snapshot exceeds limit');
    return {url: entry.url, origin: entry.origin, type: entry.data.type,
      size, bytes: copyBuffer(entry.data.bytes)};
  }
  function createObjectURL(blob) {
    const data = record(blobData, blob);
    const size = typedLength(data.bytes);
    if (urlSize() >= 256 || size > maxURLs - urlBytes)
      throw error('QuotaExceededError', 'Object URL registry limit');
    if (typeof uuid !== 'function')
      throw error('NotSupportedError', 'Object URLs require secure crypto.randomUUID');
    const sourceOrigin = origin(), url = 'blob:' + sourceOrigin + '/' + uuid();
    if (urlHas(url)) throw error('OperationError', 'Object URL identifier collision');
    const html = stringSlice(data.type, 0, 9) === 'text/html' &&
      (data.type.length === 9 || data.type[9] === ';' || data.type[9] === ' ' || data.type[9] === '\t');
    const mirrored = html && size <= 8388608;
    if (mirrored) {
      // Copy before the private native call; no mutable JS buffer is retained.
      try { if (call('frame-blob-register', url + '\n' + data.type, [], copyBuffer(data.bytes)) !== 1) throw 0; }
      catch (_) { throw error('QuotaExceededError', 'Native Blob navigation registry unavailable or full'); }
    }
    try { urlSet(url, {url, origin: sourceOrigin, data, mirrored}); }
    catch (e) { if (mirrored) call('frame-blob-revoke', url); throw e; }
    urlBytes += size;
    return url;
  }
  function revokeObjectURL(url) {
    const key = objectKey(url), entry = urlGet(key);
    if (entry) {
      if (entry.mirrored) call('frame-blob-revoke', key);
      urlBytes -= typedLength(entry.data.bytes); urlDelete(key);
    }
  }
  async function networkFetch(input, options = {}) {
    const url = string(input);
    if (url.slice(0, 5).toLowerCase() === 'blob:') {
      const method = options.method === undefined ? 'GET' : string(options.method).toUpperCase();
      if (method !== 'GET') throw error('NotSupportedError', 'Blob URLs support GET only');
      if (options.body != null) throw new TypeError('GET requests cannot have a body');
      if (options.signal != null) throw error('NotSupportedError', 'AbortSignal is not supported');
      if (options.mode != null && !['cors', 'same-origin'].includes(options.mode))
        throw error('NotSupportedError', 'Unsupported fetch mode');
      if (options.redirect != null && !['follow', 'error'].includes(options.redirect))
        throw error('NotSupportedError', 'Unsupported redirect mode');
      if (options.credentials != null && !['omit', 'same-origin', 'include'].includes(options.credentials))
        throw new TypeError('Invalid credentials mode');
      const requestedHeaders = new Headers(options.headers);
      validateHeaders(requestedHeaders);
      if ([...requestedHeaders].length) throw error('NotSupportedError', 'Blob URL request headers are not supported');
      const info = objectURLInfo(url);
      if (!info || info.origin !== origin()) throw new TypeError('Object URL is unavailable');
      const headers = new Headers({'content-length': String(info.size)});
      if (info.type) headers.set('content-type', info.type);
      return new Response(info.bytes, {status: 200, statusText: 'OK', url: info.url, headers});
    }
    if (weakHas(blobData, options.body)) {
      const data = weakGet(blobData, options.body), headers = new Headers(options.headers);
      if (data.type && !headers.has('content-type')) headers.set('content-type', data.type);
      options = {...options, headers, body: copyBuffer(data.bytes)};
    }
    return hostFetch(input, options);
  }

  class ProgressEvent extends Event {
    constructor(type, init = {}) {
      init = init == null ? {} : Object(init);
      const loaded = Number(init.loaded ?? 0), total = Number(init.total ?? 0);
      if (!Number.isFinite(loaded) || !Number.isFinite(total)) throw new TypeError('Invalid progress');
      super(type, init);
      Object.defineProperties(this, {
        lengthComputable: {value: !!init.lengthComputable, enumerable: true},
        loaded: {value: loaded, enumerable: true},
        total: {value: total, enumerable: true}
      });
    }
  }
  function emit(xhr, type, loaded = 0, total = 0, computable = false) {
    const event = type === 'readystatechange' ? new Event(type, {cancelable: false}) :
      new ProgressEvent(type, {cancelable: false, loaded, total, lengthComputable: computable});
    if (typeof dispatchTrusted === 'function') dispatchTrusted(xhr, event, 'xhr');
    else dispatch(xhr, event);
  }
  function clearTimer(s) { if (s.timer !== null) cancel(s.timer); s.timer = null; }
  function resetResponse(s) {
    s.status = 0; s.statusText = ''; s.responseURL = ''; s.responseHeaders = new Headers();
    s.text = ''; s.response = null;
  }
  function current(s, id) { return s.generation === id && s.sent; }
  function terminate(xhr, type) {
    const s = record(xhrData, xhr), id = s.generation;
    clearTimer(s); s.sent = false; resetResponse(s); s.state = 4;
    emit(xhr, 'readystatechange');
    if (s.generation !== id) return;
    emit(xhr, type);
    if (s.generation === id) emit(xhr, 'loadend');
  }
  function armTimeout(xhr) {
    const s = record(xhrData, xhr), id = s.generation;
    clearTimer(s);
    if (s.sent && s.timeout) s.timer = schedule(() => {
      if (current(s, id)) terminate(xhr, 'timeout');
    }, Math.max(0, s.timeout - (now() - s.started)));
  }
  function validateHeaders(headers) {
    let length = 0;
    for (const [name, value] of headers) {
      if (forbiddenHeaders.has(name) || /^(proxy-|sec-)/.test(name))
        throw error('NotSupportedError', 'Forbidden request header: ' + name);
      if (/[^\t\x20-\x7e]/.test(value)) throw new TypeError('Request headers must be ASCII');
      length += name.length + value.length + 4;
      if (length >= 2048) throw new RangeError('Request headers too large');
    }
  }
  function requestBody(value, headers) {
    if (value == null) return null;
    let bytes, type = '';
    if (weakHas(blobData, value)) { const data = weakGet(blobData, value); bytes = copyBytes(data.bytes); type = data.type; }
    else if (typeof value === 'string') { bytes = encode(scalarString(value)); type = 'text/plain;charset=UTF-8'; }
    else bytes = bufferSource(value);
    if (bytes) {
      if (typedLength(bytes) > 1048576) throw new RangeError('Request body exceeds 1 MiB');
      if (type && !headers.has('content-type')) headers.set('content-type', type);
      return typedBuffer(bytes);
    }
    if (typeof globalThis.URLSearchParams === 'function' && value instanceof globalThis.URLSearchParams)
      return new globalThis.URLSearchParams(value);
    if (typeof globalThis.FormData === 'function' && value instanceof globalThis.FormData) {
      const form = new globalThis.FormData();
      for (const [name, field] of value) {
        if (typeof field !== 'string') throw error('NotSupportedError', 'Only text FormData fields are supported');
        form.append(name, field);
      }
      return form;
    }
    throw error('NotSupportedError', 'Unsupported XHR request body');
  }
  class XMLHttpRequest extends EventTarget {
    constructor() {
      super();
      const s = {state: 0, sent: false, generation: 0, timeout: 0, timer: null,
        responseType: '', withCredentials: false, requestHeaders: new Headers()};
      resetResponse(s); weakSet(xhrData, this, s);
      for (const name of ['readystatechange', 'loadstart', 'progress', 'abort', 'error', 'load', 'timeout', 'loadend']) this['on' + name] = null;
    }
    open(method, url, async = true, user = null, password = null) {
      if (arguments.length < 2) throw new TypeError('open requires method and URL');
      method = string(method);
      if (!/^[!#$%&'*+.^_`|~0-9a-z-]+$/i.test(method)) throw error('SyntaxError', 'Invalid HTTP method');
      method = method.toUpperCase();
      if (['CONNECT', 'TRACE', 'TRACK'].includes(method)) throw error('SecurityError', 'Forbidden HTTP method');
      if (!['GET', 'POST', 'PUT'].includes(method)) throw error('NotSupportedError', 'XHR supports GET, POST and PUT');
      if (!async) throw error('NotSupportedError', 'Synchronous XHR is not supported');
      if (user != null || password != null) throw error('NotSupportedError', 'URL credentials are not supported');
      const parsed = new URL(string(url), baseURL());
      if (!['http:', 'https:', 'blob:'].includes(parsed.protocol)) throw error('NotSupportedError', 'Unsupported URL scheme');
      if (parsed.username || parsed.password || /^https?:\/\/[^/]*@/i.test(parsed.href))
        throw error('NotSupportedError', 'URL credentials are not supported');
      parsed.hash = '';
      const s = record(xhrData, this), changed = s.state !== 1;
      clearTimer(s); s.generation++; s.sent = false; s.method = method; s.url = parsed.href;
      s.requestHeaders = new Headers(); resetResponse(s); s.state = 1;
      if (changed) emit(this, 'readystatechange');
    }
    setRequestHeader(name, value) {
      const s = record(xhrData, this);
      if (s.state !== 1 || s.sent) throw error('InvalidStateError', 'Request is not open for headers');
      const headers = new Headers(s.requestHeaders); headers.append(name, value); validateHeaders(headers);
      s.requestHeaders = headers;
    }
    send(body = null) {
      const s = record(xhrData, this);
      if (s.state !== 1 || s.sent) throw error('InvalidStateError', 'Request is not open for sending');
      const headers = new Headers(s.requestHeaders);
      const bytes = s.method === 'GET' ? null : requestBody(body, headers);
      validateHeaders(headers);
      const id = ++s.generation;
      s.sent = true; s.started = now();
      try { armTimeout(this); } catch (e) { s.sent = false; throw e; }
      emit(this, 'loadstart');
      if (!current(s, id)) return;
      networkFetch(s.url, {method: s.method, headers, body: bytes,
        credentials: s.withCredentials ? 'include' : 'same-origin'}).then(async response => {
        if (!current(s, id)) return;
        if (!response || !Number.isInteger(response.status) || response.status < 200 || response.status > 599 ||
            typeof response.arrayBuffer !== 'function') throw new TypeError('Fetch returned an invalid response');
        s.status = response.status; s.statusText = response.statusText || ''; s.responseURL = response.url || s.url;
        s.responseURL = string(s.responseURL).split('#')[0];
        s.responseHeaders = new Headers();
        for (const [name, value] of response.headers) if (!hiddenHeaders.has(name.toLowerCase())) s.responseHeaders.append(name, value);
        s.state = 2; emit(this, 'readystatechange');
        if (!current(s, id)) return;
        const body = await response.arrayBuffer();
        if (!current(s, id)) return;
        const size = bufferLength(body);
        if (size > maxBlob) throw error('QuotaExceededError', 'Response exceeds 32 MiB');
        const data = copyBytes(new U8(body));
        const length = typedLength(data);
        const lengthHeader = s.responseHeaders.get('content-length');
        let total = /^\d+$/.test(lengthHeader || '') ? Number(lengthHeader) : 0;
        if (!Number.isSafeInteger(total) || total < 0) total = 0;
        if (s.responseType === '' || s.responseType === 'text' || s.responseType === 'json') s.text = utf8(data);
        if (length) {
          s.state = 3; emit(this, 'readystatechange');
          if (!current(s, id)) return;
          emit(this, 'progress', length, total, total > 0);
          if (!current(s, id)) return;
        }
        if (s.responseType === 'json') { try { s.response = JSON.parse(s.text); } catch (_) { s.response = null; } }
        else if (s.responseType === 'arraybuffer') s.response = typedBuffer(data);
        else if (s.responseType === 'blob') s.response = makeBlob(data, mime(s.responseHeaders.get('content-type') || ''));
        clearTimer(s); s.sent = false; s.state = 4;
        emit(this, 'readystatechange');
        if (s.generation !== id) return;
        emit(this, 'load', length, total, total > 0);
        if (s.generation === id) emit(this, 'loadend', length, total, total > 0);
      }).catch(() => { if (current(s, id)) terminate(this, 'error'); });
    }
    abort() {
      const s = record(xhrData, this), id = s.generation;
      if (s.sent) terminate(this, 'abort');
      if (s.generation === id) {
        s.generation++; clearTimer(s); s.sent = false;
        if (s.state === 4) { s.state = 0; resetResponse(s); }
      }
    }
    getResponseHeader(name) {
      const s = record(xhrData, this); name = string(name).toLowerCase();
      if (s.state < 2 || hiddenHeaders.has(name)) return null;
      try { return s.responseHeaders.get(name); } catch (_) { return null; }
    }
    getAllResponseHeaders() {
      const s = record(xhrData, this);
      if (s.state < 2) return '';
      return [...s.responseHeaders].sort((a, b) => a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0)
        .map(([name, value]) => name + ': ' + value + '\r\n').join('');
    }
    get readyState() { return record(xhrData, this).state; }
    get status() { return record(xhrData, this).status; }
    get statusText() { return record(xhrData, this).statusText; }
    get responseURL() { return record(xhrData, this).responseURL; }
    get responseText() {
      const s = record(xhrData, this);
      if (s.responseType !== '' && s.responseType !== 'text') throw error('InvalidStateError', 'Response is not text');
      return s.state >= 3 ? s.text : '';
    }
    get response() {
      const s = record(xhrData, this);
      return s.responseType === '' || s.responseType === 'text' ? this.responseText : s.state === 4 ? s.response : null;
    }
    get responseType() { return record(xhrData, this).responseType; }
    set responseType(value) {
      const s = record(xhrData, this); value = string(value);
      if (s.state >= 3) throw error('InvalidStateError', 'Response type cannot change during loading or after a request');
      if (!['', 'text', 'json', 'arraybuffer', 'blob'].includes(value)) throw error('NotSupportedError', 'Unsupported response type');
      s.responseType = value;
    }
    get timeout() { return record(xhrData, this).timeout; }
    set timeout(value) {
      const s = record(xhrData, this), n = Number(value);
      if (!Number.isFinite(n) || n < 0 || n > 0xffffffff) throw new TypeError('Invalid timeout');
      s.timeout = Math.trunc(n); armTimeout(this);
    }
    get withCredentials() { return record(xhrData, this).withCredentials; }
    set withCredentials(value) {
      const s = record(xhrData, this);
      if (s.sent || s.state > 1) throw error('InvalidStateError', 'Credentials cannot change during or after a request');
      s.withCredentials = !!value;
    }
    get [Symbol.toStringTag]() { return 'XMLHttpRequest'; }
  }
  for (const [name, value] of Object.entries({UNSENT: 0, OPENED: 1, HEADERS_RECEIVED: 2, LOADING: 3, DONE: 4})) {
    Object.defineProperty(XMLHttpRequest, name, {value, enumerable: true});
    Object.defineProperty(XMLHttpRequest.prototype, name, {value, enumerable: true});
  }
  Object.defineProperties(URL, {
    createObjectURL: {value: createObjectURL, writable: true, configurable: true},
    revokeObjectURL: {value: revokeObjectURL, writable: true, configurable: true}
  });
  Object.assign(globalThis, {Blob, File, ProgressEvent, XMLHttpRequest, fetch: networkFetch});
  return Object.freeze({objectURLInfo, fetch: networkFetch});
};
