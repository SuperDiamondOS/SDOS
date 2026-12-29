#!/usr/bin/env python3
"""Finish a program linked with posix64.ld (ld --emit-relocs) for the SDOS loader.

- thread-local sections become a plain template (the loader rejects SHF_TLS)
- relocations whose value does not depend on the load address are dropped
- absolute addresses in .got get relocations, which ld does not emit
- the header is marked "SDPOSIX": exec() then passes arguments, environment
  and open files instead of an SDOS command line
- ring 3 is recorded in e_flags, and the file is packed without page padding

Usage: postlink.py INPUT OUTPUT
"""
import struct
import sys

EHDR = struct.Struct('<16sHHIQQQIHHHHHH')
SHDR = struct.Struct('<IIQQQQIIQQ')
RELA = struct.Struct('<QQq')
SYM = struct.Struct('<IBBHQQ')
SYMTAB, RELATYPE, NOBITS = 2, 4, 8
ALLOC, TLS = 2, 0x400
ABS64, PC32, PLT32, ABS32, ABS32S = 1, 2, 4, 10, 11
# GOTPCREL, GOTTPOFF, TPOFF32, GOTPC32_TLSDESC, TLSDESC_CALL, GOTPCRELX, REX_GOTPCRELX:
# the linker has already stored a final value inside the image.
FINAL = {9, 22, 23, 34, 35, 41, 42}
RING3 = 0x53440001


def finish(data):
    head = list(EHDR.unpack_from(data, 0))
    if head[0][:6] != b'\x7fELF\x02\x01' or head[1] != 2:
        raise ValueError('not an executable little-endian ELF64 file')
    count, names_index, table = head[12], head[13], head[6]
    sections = [list(SHDR.unpack_from(data, table + i * SHDR.size)) for i in range(count)]
    body = [b'' if s[1] in (0, NOBITS) else bytes(data[s[4]:s[4] + s[5]]) for s in sections]
    text = body[names_index]

    def name(s):
        return text[s[0]:text.index(b'\0', s[0])].decode()

    symbol_index = next(i for i, s in enumerate(sections) if s[1] == SYMTAB)
    symbols, anchor = bytearray(body[symbol_index]), 0
    for i in range(len(symbols) // SYM.size):
        n, info, other, where, value, size = SYM.unpack_from(symbols, i * SYM.size)
        if i and not where and info >> 4 == 2:      # weak and absent: address 0
            SYM.pack_into(symbols, i * SYM.size, n, info, other, 0xfff1, 0, size)
        elif where and where < count and not anchor and sections[where][2] & ALLOC and not sections[where][2] & TLS:
            anchor = i
    body[symbol_index] = bytes(symbols)
    for i, s in enumerate(sections):
        if s[1] != RELATYPE or not sections[s[7]][2] & ALLOC:
            continue
        kept = bytearray()
        for at, info, addend in RELA.iter_unpack(body[i]):
            kind = info & 0xffffffff
            if kind == 0 or kind in FINAL:
                continue
            if kind not in (ABS64, PC32, PLT32, ABS32, ABS32S):
                raise ValueError(f'relocation type {kind} at {at:#x} in {name(sections[s[7]])}')
            kept += RELA.pack(at, info, addend)
        body[i], s[5] = bytes(kept), len(kept)
    for i in range(count):
        s = sections[i]
        if name(s) == '.got' and s[1] != NOBITS and s[5]:
            limit = max(t[3] + t[5] for t in sections if t[2] & ALLOC)
            rows = b''.join(RELA.pack(s[3] + o, anchor << 32 | ABS64, 0) for o in range(0, s[5] - 7, 8)
                            if 0 < struct.unpack_from('<Q', body[i], o)[0] < limit)
            if rows:
                sections.append([s[0], RELATYPE, 0, 0, 0, len(rows), symbol_index, i, 8, RELA.size])
                body.append(rows)
    for s in sections:
        if s[2] & TLS:
            s[2] &= ~TLS
            if s[1] == NOBITS:
                s[2] &= ~ALLOC
    out = bytearray(EHDR.size)
    for s, content in zip(sections, body):
        if not content:
            s[4] = 0
            continue
        out += bytes(-len(out) % 16)
        s[4] = len(out)
        out += content
    out += bytes(-len(out) % 8)
    head[0] = head[0][:9] + b'SDPOSIX'
    head[5], head[6], head[7], head[9], head[10], head[12] = 0, len(out), RING3, 0, 0, len(sections)
    for s in sections:
        out += SHDR.pack(*s)
    EHDR.pack_into(out, 0, *head)
    return bytes(out)


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    with open(sys.argv[1], 'rb') as f:
        result = finish(f.read())
    with open(sys.argv[2], 'wb') as f:
        f.write(result)
