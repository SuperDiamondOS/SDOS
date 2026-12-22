#!/usr/bin/env python3
"""SDOS_POSTLINK hook: repack an x86_64 ELF app/library without page padding.

The SDOS ELF64 loader (src/kernel/arch_specific/x86_64/elf.c) places
sections by their section headers, never program headers, so file offsets
need no page alignment. module64.ld aligns VMAs to 4 KiB, which makes ld pad
the file too; this rewrites the file with sections packed at 16-byte
alignment and no program headers. Addresses, contents, symbols and
relocations are unchanged.

Usage: pack_elf64.py INPUT OUTPUT
"""
import struct
import sys

EHDR = struct.Struct('<16sHHIQQQIHHHHHH')
SHDR = struct.Struct('<IIQQQQIIQQ')
SHT_NOBITS = 8


def pack(data):
    (ident, etype, machine, version, entry, phoff, shoff, flags, ehsize,
     phentsize, phnum, shentsize, shnum, shstrndx) = EHDR.unpack_from(data, 0)
    if ident[:4] != b'\x7fELF' or ident[4] != 2 or ident[5] != 1:
        raise ValueError('not a little-endian ELF64 file')
    if shentsize != SHDR.size or not shnum:
        raise ValueError('unexpected section header table')
    sections = [list(SHDR.unpack_from(data, shoff + i * SHDR.size)) for i in range(shnum)]
    out = bytearray(EHDR.size)
    for s in sections[1:]:
        kind, offset, size = s[1], s[4], s[5]
        if kind == SHT_NOBITS or not size:
            s[4] = 0
            continue
        while len(out) % 16:
            out.append(0)
        s[4] = len(out)
        out += data[offset:offset + size]
    while len(out) % 8:
        out.append(0)
    table = len(out)
    for s in sections:
        out += SHDR.pack(*s)
    EHDR.pack_into(out, 0, ident, etype, machine, version, entry, 0, table, flags,
                   ehsize, 0, 0, shentsize, shnum, shstrndx)
    return bytes(out)


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    with open(sys.argv[1], 'rb') as f:
        data = f.read()
    with open(sys.argv[2], 'wb') as f:
        f.write(pack(data))


if __name__ == '__main__':
    main()
