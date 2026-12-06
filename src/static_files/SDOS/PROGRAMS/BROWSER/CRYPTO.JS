/* Load before WEB.JS; inside its closure call __installCrypto(call), then delete
   __installCrypto. The native hook must return exactly n[0] secure bytes as an
   ArrayBuffer for ('crypto-random', '', [length]), or throw. No RNG fallback.
   Hashes implement FIPS 180-4. Only digest algorithms are supported by subtle. */
globalThis.__installCrypto = function (call) {
  'use strict';
  if (typeof call !== 'function') throw new TypeError('A secure native entropy hook is required');

  const U8 = Uint8Array, U32 = Uint32Array;
  const typed = Object.getPrototypeOf(U8.prototype);
  const getter = (prototype, name) => Function.prototype.call.bind(Object.getOwnPropertyDescriptor(prototype, name).get);
  const bufferLength = getter(ArrayBuffer.prototype, 'byteLength');
  const typedBuffer = getter(typed, 'buffer'), typedOffset = getter(typed, 'byteOffset');
  const typedLength = getter(typed, 'byteLength'), typedName = getter(typed, Symbol.toStringTag);
  const dataBuffer = getter(DataView.prototype, 'buffer'), dataOffset = getter(DataView.prototype, 'byteOffset');
  const dataLength = getter(DataView.prototype, 'byteLength');
  const isView = ArrayBuffer.isView, setBytes = Function.prototype.call.bind(U8.prototype.set);
  const NativeDOMException = globalThis.DOMException;
  const integerTypes = new Set(['Int8Array', 'Uint8Array', 'Uint8ClampedArray', 'Int16Array',
    'Uint16Array', 'Int32Array', 'Uint32Array', 'BigInt64Array', 'BigUint64Array']);
  const two32 = 0x100000000;

  function error(name, message) {
    if (typeof NativeDOMException === 'function') return new NativeDOMException(message, name);
    const result = new Error(message);
    result.name = name;
    result.code = name === 'TypeMismatchError' ? 17 : name === 'QuotaExceededError' ? 22 : name === 'NotSupportedError' ? 9 : 0;
    return result;
  }

  function copySource(value) {
    let buffer = value, offset = 0, length;
    if (isView(value)) {
      const dataView = typedName(value) === undefined;
      buffer = dataView ? dataBuffer(value) : typedBuffer(value);
      offset = dataView ? dataOffset(value) : typedOffset(value);
      length = dataView ? dataLength(value) : typedLength(value);
      bufferLength(buffer); // BufferSource excludes SharedArrayBuffer, even through a view.
    } else {
      length = bufferLength(buffer);
    }
    return new U8(new U8(buffer, offset, length)); // Snapshot before returning a Promise.
  }

  function fillRandom(array) {
    if (!isView(array)) throw new TypeError('Expected an integer typed array');
    if (!integerTypes.has(typedName(array))) throw error('TypeMismatchError', 'Expected an integer typed array');
    const length = typedLength(array);
    if (length > 65536) throw error('QuotaExceededError', 'Random requests are limited to 65536 bytes');
    const target = new U8(typedBuffer(array), typedOffset(array), length);
    if (!length) return array;
    const result = call('crypto-random', '', [length]); // Host failures intentionally propagate.
    let source;
    try {
      if (bufferLength(result) !== length) throw new TypeError('Incorrect entropy length');
      source = new U8(result);
    } catch (_) {
      throw error('OperationError', 'Native entropy hook returned an invalid buffer');
    }
    setBytes(target, source);
    return array;
  }

  function algorithmName(algorithm) {
    let name;
    if (typeof algorithm === 'string') name = algorithm;
    else if (algorithm !== null && (typeof algorithm === 'object' || typeof algorithm === 'function')) {
      name = algorithm.name;
      if (name === undefined) throw new TypeError('Algorithm.name is required');
      if (typeof name === 'symbol') throw new TypeError('Invalid algorithm name');
      name = String(name);
    } else throw new TypeError('Expected an algorithm name or dictionary');
    // Registered names are ASCII case-insensitive, not Unicode case-folded.
    return name.replace(/[a-z]/g, character => character.toUpperCase());
  }

  function padded(input, blockSize, lengthSize) {
    const size = Math.ceil((input.length + 1 + lengthSize) / blockSize) * blockSize;
    const bytes = new U8(size);
    setBytes(bytes, input);
    bytes[input.length] = 0x80;
    // Split the byte count before multiplying: do not truncate at 2^32 bits.
    let low = (input.length * 8) >>> 0, high = Math.floor(input.length / 0x20000000);
    for (let i = 0; i < 4; i++) {
      bytes[size - 1 - i] = low & 255;
      bytes[size - 5 - i] = high & 255;
      low >>>= 8;
      high >>>= 8;
    }
    return bytes;
  }

  function read32(bytes, offset) {
    return ((bytes[offset] << 24) | (bytes[offset + 1] << 16) | (bytes[offset + 2] << 8) | bytes[offset + 3]) >>> 0;
  }

  function outputWords(words, count) {
    const output = new U8(count * 4);
    for (let i = 0; i < count; i++) {
      output[i * 4] = words[i] >>> 24;
      output[i * 4 + 1] = words[i] >>> 16;
      output[i * 4 + 2] = words[i] >>> 8;
      output[i * 4 + 3] = words[i];
    }
    return output.buffer;
  }

  const rol = (word, bits) => (word << bits) | (word >>> (32 - bits));
  const ror = (word, bits) => (word >>> bits) | (word << (32 - bits));

  function sha1(input) {
    const bytes = padded(input, 64, 8), w = new U32(80);
    const h = new U32([0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0]);
    for (let offset = 0; offset < bytes.length; offset += 64) {
      for (let i = 0; i < 16; i++) w[i] = read32(bytes, offset + i * 4);
      for (let i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
      let [a, b, c, d, e] = h;
      for (let i = 0; i < 80; i++) {
        const f = i < 20 ? (b & c) | (~b & d) : i < 40 ? b ^ c ^ d : i < 60 ? (b & c) | (b & d) | (c & d) : b ^ c ^ d;
        const k = i < 20 ? 0x5a827999 : i < 40 ? 0x6ed9eba1 : i < 60 ? 0x8f1bbcdc : 0xca62c1d6;
        const next = (rol(a, 5) + f + e + k + w[i]) >>> 0;
        e = d; d = c; c = rol(b, 30); b = a; a = next;
      }
      h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    return outputWords(h, 5);
  }

  const k256 = new U32([
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
  ]);

  function sha256(input) {
    const bytes = padded(input, 64, 8), w = new U32(64);
    const h = new U32([0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19]);
    for (let offset = 0; offset < bytes.length; offset += 64) {
      for (let i = 0; i < 16; i++) w[i] = read32(bytes, offset + i * 4);
      for (let i = 16; i < 64; i++) {
        const x = w[i - 15], y = w[i - 2];
        w[i] = w[i - 16] + (ror(x, 7) ^ ror(x, 18) ^ (x >>> 3)) + w[i - 7] + (ror(y, 17) ^ ror(y, 19) ^ (y >>> 10));
      }
      let [a, b, c, d, e, f, g, v] = h;
      for (let i = 0; i < 64; i++) {
        const t1 = (v + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + k256[i] + w[i]) >>> 0;
        const t2 = ((ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c))) >>> 0;
        v = g; g = f; f = e; e = (d + t1) >>> 0; d = c; c = b; b = a; a = (t1 + t2) >>> 0;
      }
      h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += v;
    }
    return outputWords(h, 8);
  }

  function words64(hex) {
    const words = hex.split(' '), result = new U32(words.length * 2);
    for (let i = 0; i < words.length; i++) {
      result[i * 2] = parseInt(words[i].slice(0, 8), 16);
      result[i * 2 + 1] = parseInt(words[i].slice(8), 16);
    }
    return result;
  }

  const k512 = words64(
    '428a2f98d728ae22 7137449123ef65cd b5c0fbcfec4d3b2f e9b5dba58189dbbc 3956c25bf348b538 59f111f1b605d019 923f82a4af194f9b ab1c5ed5da6d8118 ' +
    'd807aa98a3030242 12835b0145706fbe 243185be4ee4b28c 550c7dc3d5ffb4e2 72be5d74f27b896f 80deb1fe3b1696b1 9bdc06a725c71235 c19bf174cf692694 ' +
    'e49b69c19ef14ad2 efbe4786384f25e3 0fc19dc68b8cd5b5 240ca1cc77ac9c65 2de92c6f592b0275 4a7484aa6ea6e483 5cb0a9dcbd41fbd4 76f988da831153b5 ' +
    '983e5152ee66dfab a831c66d2db43210 b00327c898fb213f bf597fc7beef0ee4 c6e00bf33da88fc2 d5a79147930aa725 06ca6351e003826f 142929670a0e6e70 ' +
    '27b70a8546d22ffc 2e1b21385c26c926 4d2c6dfc5ac42aed 53380d139d95b3df 650a73548baf63de 766a0abb3c77b2a8 81c2c92e47edaee6 92722c851482353b ' +
    'a2bfe8a14cf10364 a81a664bbc423001 c24b8b70d0f89791 c76c51a30654be30 d192e819d6ef5218 d69906245565a910 f40e35855771202a 106aa07032bbd1b8 ' +
    '19a4c116b8d2d0c8 1e376c085141ab53 2748774cdf8eeb99 34b0bcb5e19b48a8 391c0cb3c5c95a63 4ed8aa4ae3418acb 5b9cca4f7763e373 682e6ff3d6b2b8a3 ' +
    '748f82ee5defb2fc 78a5636f43172f60 84c87814a1f0ab72 8cc702081a6439ec 90befffa23631e28 a4506cebde82bde9 bef9a3f7b2c67915 c67178f2e372532b ' +
    'ca273eceea26619c d186b8c721c0c207 eada7dd6cde0eb1e f57d4f7fee6ed178 06f067aa72176fba 0a637dc5a2c898a6 113f9804bef90dae 1b710b35131c471b ' +
    '28db77f523047d84 32caab7b40c72493 3c9ebe0a15c9bebc 431d67c49c100d4c 4cc5d4becb3e42b6 597f299cfc657e2a 5fcb6fab3ad6faec 6c44198c4a475817');
  const iv512 = words64('6a09e667f3bcc908 bb67ae8584caa73b 3c6ef372fe94f82b a54ff53a5f1d36f1 510e527fade682d1 9b05688c2b3e6c1f 1f83d9abfb41bd6b 5be0cd19137e2179');
  const iv384 = words64('cbbb9d5dc1059ed8 629a292a367cd507 9159015a3070dd17 152fecd8f70e5939 67332667ffc00b31 8eb44a8768581511 db0c2e0d64f98fa7 47b5481dbefa4fa4');

  // Return the high half of a rotated pair; swap arguments for its low half.
  function rotate64(high, low, count) {
    return count < 32 ? (high >>> count) | (low << (32 - count)) : (low >>> (count - 32)) | (high << (64 - count));
  }

  function sha512(input, is384) {
    const bytes = padded(input, 128, 16), wh = new U32(80), wl = new U32(80);
    const state = new U32(is384 ? iv384 : iv512);
    for (let offset = 0; offset < bytes.length; offset += 128) {
      for (let i = 0; i < 16; i++) { wh[i] = read32(bytes, offset + i * 8); wl[i] = read32(bytes, offset + i * 8 + 4); }
      for (let i = 16; i < 80; i++) {
        const xh = wh[i - 15], xl = wl[i - 15], yh = wh[i - 2], yl = wl[i - 2];
        const s0h = (rotate64(xh, xl, 1) ^ rotate64(xh, xl, 8) ^ (xh >>> 7)) >>> 0;
        const s0l = (rotate64(xl, xh, 1) ^ rotate64(xl, xh, 8) ^ ((xl >>> 7) | (xh << 25))) >>> 0;
        const s1h = (rotate64(yh, yl, 19) ^ rotate64(yh, yl, 61) ^ (yh >>> 6)) >>> 0;
        const s1l = (rotate64(yl, yh, 19) ^ rotate64(yl, yh, 61) ^ ((yl >>> 6) | (yh << 26))) >>> 0;
        const low = wl[i - 16] + s0l + wl[i - 7] + s1l;
        wh[i] = wh[i - 16] + s0h + wh[i - 7] + s1h + Math.floor(low / two32);
        wl[i] = low;
      }
      let [ah, al, bh, bl, ch, cl, dh, dl, eh, el, fh, fl, gh, gl, hh, hl] = state;
      for (let i = 0; i < 80; i++) {
        const s1h = (rotate64(eh, el, 14) ^ rotate64(eh, el, 18) ^ rotate64(eh, el, 41)) >>> 0;
        const s1l = (rotate64(el, eh, 14) ^ rotate64(el, eh, 18) ^ rotate64(el, eh, 41)) >>> 0;
        let t1l = hl + s1l + (((el & fl) ^ (~el & gl)) >>> 0) + k512[i * 2 + 1] + wl[i];
        const t1h = (hh + s1h + (((eh & fh) ^ (~eh & gh)) >>> 0) + k512[i * 2] + wh[i] + Math.floor(t1l / two32)) >>> 0;
        t1l >>>= 0;
        const s0h = (rotate64(ah, al, 28) ^ rotate64(ah, al, 34) ^ rotate64(ah, al, 39)) >>> 0;
        const s0l = (rotate64(al, ah, 28) ^ rotate64(al, ah, 34) ^ rotate64(al, ah, 39)) >>> 0;
        let t2l = s0l + (((al & bl) ^ (al & cl) ^ (bl & cl)) >>> 0);
        const t2h = (s0h + (((ah & bh) ^ (ah & ch) ^ (bh & ch)) >>> 0) + Math.floor(t2l / two32)) >>> 0;
        t2l >>>= 0;
        hh = gh; hl = gl; gh = fh; gl = fl; fh = eh; fl = el;
        const nextE = dl + t1l;
        eh = (dh + t1h + Math.floor(nextE / two32)) >>> 0; el = nextE >>> 0;
        dh = ch; dl = cl; ch = bh; cl = bl; bh = ah; bl = al;
        const nextA = t1l + t2l;
        ah = (t1h + t2h + Math.floor(nextA / two32)) >>> 0; al = nextA >>> 0;
      }
      const round = [ah, al, bh, bl, ch, cl, dh, dl, eh, el, fh, fl, gh, gl, hh, hl];
      for (let i = 0; i < 16; i += 2) {
        const low = state[i + 1] + round[i + 1];
        state[i] += round[i] + Math.floor(low / two32);
        state[i + 1] = low;
      }
    }
    return outputWords(state, is384 ? 12 : 16);
  }

  const token = {};
  let crypto, subtle;
  class SubtleCrypto {
    constructor(secret) { if (secret !== token) throw new TypeError('Illegal constructor'); }
    async digest(algorithm, data) {
      if (this !== subtle) throw new TypeError('Illegal invocation');
      const input = copySource(data), name = algorithmName(algorithm);
      if (name === 'SHA-1') return sha1(input);
      if (name === 'SHA-256') return sha256(input);
      if (name === 'SHA-384') return sha512(input, true);
      if (name === 'SHA-512') return sha512(input, false);
      throw error('NotSupportedError', 'Unsupported digest algorithm: ' + name);
    }
    get [Symbol.toStringTag]() { return 'SubtleCrypto'; }
  }
  class Crypto {
    constructor(secret) { if (secret !== token) throw new TypeError('Illegal constructor'); }
    get subtle() {
      if (this !== crypto) throw new TypeError('Illegal invocation');
      return subtle;
    }
    getRandomValues(array) {
      if (this !== crypto) throw new TypeError('Illegal invocation');
      return fillRandom(array);
    }
    randomUUID() {
      if (this !== crypto) throw new TypeError('Illegal invocation');
      const bytes = fillRandom(new U8(16));
      bytes[6] = (bytes[6] & 15) | 64;
      bytes[8] = (bytes[8] & 63) | 128;
      let uuid = '';
      for (let i = 0; i < 16; i++) {
        if (i === 4 || i === 6 || i === 8 || i === 10) uuid += '-';
        uuid += (bytes[i] + 256).toString(16).slice(1);
      }
      return uuid;
    }
    get [Symbol.toStringTag]() { return 'Crypto'; }
  }
  subtle = new SubtleCrypto(token);
  crypto = new Crypto(token);
  Object.defineProperties(globalThis, {
    Crypto: {value: Crypto, writable: true, configurable: true},
    SubtleCrypto: {value: SubtleCrypto, writable: true, configurable: true},
    crypto: {get: () => crypto, enumerable: true, configurable: true}
  });
  return crypto;
};
