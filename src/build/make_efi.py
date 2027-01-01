#!/usr/bin/env python3
"""make_efi.py LINKED.elf OUTPUT.efi: a 64-bit UEFI program from a linked ELF file.

The ELF file is linked at address 0 with --emit-relocs (src/bootldr/efi/x86_64/boot.ld): .text and
.data on pages of their own. Code finds everything relative to itself; what is left are 64-bit
addresses, which become the relocation table of the PE file."""
import struct
import sys
from pathlib import Path

R_NONE, R_64, R_PC32, R_PLT32 = 0, 1, 2, 4
PAGE, FILE = 0x1000, 0x200


def up(value, step):
    return (value + step - 1) // step * step


def read(path):
    data = Path(path).read_bytes()
    if data[:6] != b'\x7fELF\x02\x01':
        raise ValueError('Not a 64-bit ELF file: ' + str(path))
    entry, offset, size, count, names = (*struct.unpack_from('<Q', data, 24), *struct.unpack_from('<Q', data, 40),
                                         *struct.unpack_from('<HHH', data, 58))
    headers = [struct.unpack_from('<IIQQQQIIQQ', data, offset + i * size) for i in range(count)]
    strings = headers[names][4]
    return data, entry, [(data[strings + h[0]:data.index(b'\0', strings + h[0])].decode(), h) for h in headers]


def convert(source):
    data, entry, sections = read(source)
    parts, places = [], []
    for name, (_, kind, flags, address, offset, size, *_rest) in sections:
        if kind == 4:                                   # SHT_RELA
            for at in range(offset, offset + size, 24):
                where, info, _addend = struct.unpack_from('<QQq', data, at)
                target = sections[_rest[1]][1]          # the section it is for
                if not target[2] & 2:                   # not loaded
                    continue
                if info & 0xffffffff == R_64:
                    places.append(where)
                elif info & 0xffffffff not in (R_NONE, R_PC32, R_PLT32):
                    raise ValueError('%s holds an address of %s that cannot move (type %d at 0x%x)' % (
                        source, name, info & 0xffffffff, where))
        if flags & 2 and size:
            if name not in ('.text', '.data', '.bss'):
                raise ValueError('Unexpected section %s in %s' % (name, source))
            parts.append((name, address, size, b'' if kind == 8 else data[offset:offset + size]))
    blocks = {}
    for where in sorted(places):
        blocks.setdefault(where & ~0xfff, []).append(0xA000 | where & 0xfff)
    table = b''
    for page, entries in (blocks or {PAGE: [0, 0]}).items():
        entries += [0] * (len(entries) % 2)
        table += struct.pack('<II%dH' % len(entries), page, 8 + 2 * len(entries), *entries)
    parts.append(('.reloc', up(max(a + s for _, a, s, _ in parts), PAGE), len(table), table))

    headers = up(0x40 + 4 + 20 + 240 + 40 * len(parts), FILE)
    rights = {'.text': 0x60000020, '.data': 0xC0000040, '.bss': 0xC0000080, '.reloc': 0x42000040}
    listing, body = b'', b''
    for name, address, size, content in parts:
        if address % PAGE or address < PAGE:
            raise ValueError('%s does not begin on a page' % name)
        content += bytes(-len(content) % FILE)
        listing += struct.pack('<8sIIIIIIHHI', name.encode(), size, address, len(content),
                               headers + len(body) if content else 0, 0, 0, 0, 0, rights[name])
        body += content
    end = up(parts[-1][1] + parts[-1][2], PAGE)
    code = next(p for p in parts if p[0] == '.text')
    directories = bytearray(16 * 8)
    struct.pack_into('<II', directories, 5 * 8, parts[-1][1], parts[-1][2])
    # machine x86-64, no time; executable and may use high addresses; UEFI application
    file_header = struct.pack('<HHIIIHH', 0x8664, len(parts), 0, 0, 0, 240, 0x022)
    optional = struct.pack('<HBBIIIIIQIIHHHHHHIIIIHHQQQQII', 0x20b, 1, 0, up(code[2], FILE), 0, 0, entry, code[1],
                           0, PAGE, FILE, 0, 0, 0, 0, 2, 0, 0, end, headers, 0, 10, 0, 0x20000, 0x1000, 0x100000, 0x1000, 0, 16)
    dos = bytearray(0x40)
    dos[:2] = b'MZ'
    struct.pack_into('<I', dos, 0x3c, 0x40)
    head = bytes(dos) + b'PE\0\0' + file_header + optional + bytes(directories) + listing
    return head + bytes(headers - len(head)) + body


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    try:
        Path(sys.argv[2]).write_bytes(convert(sys.argv[1]))
    except (OSError, ValueError, struct.error) as error:
        sys.exit('make_efi.py: ' + str(error))
