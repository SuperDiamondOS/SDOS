"""Reads the screen of the virtual machine as text.

Text mode: the characters are taken straight from the VGA text memory.
Graphics: SDOS draws its interface with a fixed 8x8 font (SDOS/FONTS/GUI.FNT), so letters can be
recognised exactly by comparing pixels, in normal and in double size (titles). No OCR program is needed.
"""
import re
import struct
import zlib
from pathlib import Path

import numpy

FONT = Path(__file__).resolve().parents[2] / 'src/static_files/SDOS/FONTS/GUI.FNT'
TEXT_SIZE = (720, 400)


def load_font(path=FONT):
    """{the 64 pixels of a letter as a number: letter}"""
    data = path.read_bytes()
    letters = {}
    for code in range(33, 127):
        letters.setdefault(int.from_bytes(data[code * 8:code * 8 + 8], 'big'), chr(code))
    letters.pop(0, None)
    return letters


class Reader:
    def __init__(self, font=FONT):
        self.letters = load_font(font)
        self.keys = numpy.array(sorted(self.letters), dtype=numpy.uint64)
        self.maybe = numpy.zeros(65536, dtype=bool)
        self.maybe[self.short(self.keys)] = True
        self.seen = None, []

    @staticmethod
    def short(cells):
        """16 bits of a cell: most cells are no letter, and this shows it quickly."""
        return (cells * numpy.uint64(0x9E3779B97F4A7C15)) >> numpy.uint64(48)

    def find(self, colors):
        """[(y, x, letter)] in a picture of color numbers."""
        # Strips fit into the cache of the processor and have few colors. Each one also gets the 7 rows below it.
        return [(y + top, x, letter) for top in range(0, colors.shape[0] - 7, 32)
                for y, x, letter in self.find_in_strip(colors[top:top + 39])]

    def find_in_strip(self, colors):
        height, width = colors.shape
        if height < 8 or width < 8:
            return []
        found = []
        values, counts = numpy.unique(colors, return_counts=True)
        for color in values[(counts >= 6)]:
            same = (colors == color)
            # Eight neighbouring pixels as one byte, then eight rows as one 64-bit number.
            rows = numpy.zeros((height, width - 7), dtype=numpy.uint8)
            for bit in range(8):
                rows = (rows << numpy.uint8(1)) | same[:, bit:width - 7 + bit]
            cells = numpy.zeros((height - 7, width - 7), dtype=numpy.uint64)
            for row in range(8):
                cells = (cells << numpy.uint64(8)) | rows[row:height - 7 + row]
            ys, xs = numpy.nonzero(self.maybe[self.short(cells)])
            for y, x, cell in zip(ys.tolist(), xs.tolist(), cells[ys, xs].tolist()):
                if cell in self.letters:
                    found.append((y, x, self.letters[cell]))
        return found

    @staticmethod
    def join(found):
        """Letters side by side become lines: [(y, x, text)]"""
        rows = {}
        for y, x, letter in found:
            rows.setdefault((y, x % 8), {})[x] = letter
        lines = []
        for (y, _), row in rows.items():
            start = last = None
            text = ''
            for x in sorted(row) + [None]:
                if x is not None and last is not None and x - last <= 24:
                    text += ' ' * ((x - last) // 8 - 1) + row[x]
                else:
                    if len(re.sub(r'[^A-Za-z0-9]', '', text)) >= 2:
                        lines.append((y, start, text))
                    start, text = x, row[x] if x is not None else ''
                last = x
        return lines

    def lines(self, picture):
        """Text of an RGB picture from top to bottom: [(y, x, text)] in screen pixels."""
        content = picture.tobytes()
        if content == self.seen[0]:
            return self.seen[1]
        rgb = picture.astype(numpy.uint32)
        colors = (rgb[:, :, 0] << 16) | (rgb[:, :, 1] << 8) | rgb[:, :, 2]
        lines = self.join(self.find(colors))
        for top in (0, 1):
            for left in (0, 1):
                part = colors[top:, left:]
                part = part[:part.shape[0] // 2 * 2, :part.shape[1] // 2 * 2]
                corner = part[::2, ::2]
                # Double size: all four pixels of a block are the same.
                same = (corner == part[1::2, ::2]) & (corner == part[::2, 1::2]) & (corner == part[1::2, 1::2])
                mixed = numpy.where(same, corner, numpy.uint32(0xffffffff))
                lines += [(y * 2 + top, x * 2 + left, text) for y, x, text in self.join(self.find(mixed))]
        self.seen = content, sorted(set(lines))
        return self.seen[1]


def read_ppm(path):
    data = Path(path).read_bytes()
    match = re.match(rb'P6\s+(\d+)\s+(\d+)\s+255\s', data)
    if not match:
        raise ValueError('not a P6 picture')
    width, height = int(match[1]), int(match[2])
    body = data[match.end():]
    if len(body) < width * height * 3:
        raise ValueError('the picture is not complete')
    return numpy.frombuffer(body, dtype=numpy.uint8, count=width * height * 3).reshape(height, width, 3)


def png(picture, level=6):
    height, width, _ = picture.shape
    raw = b''.join(b'\0' + picture[y].tobytes() for y in range(height))

    def chunk(name, data):
        return struct.pack('>I', len(data)) + name + data + struct.pack('>I', zlib.crc32(name + data))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(raw, level)) + chunk(b'IEND', b''))


def write_png(path, picture):
    Path(path).write_bytes(png(picture))


def vga_text(memory):
    """The 80x25 characters of VGA text memory."""
    lines = []
    for row in range(25):
        line = memory[row * 160:(row + 1) * 160:2]
        lines.append(''.join(chr(c) if 32 <= c < 127 else ' ' for c in line).rstrip())
    while lines and not lines[-1]:
        lines.pop()
    return lines
