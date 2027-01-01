#!/usr/bin/env python3
"""PAK: every folder and file of one volume, with its attributes, times, properties and contents.

  pak.py list FILE             what is in it
  pak.py check FILE            reads everything and compares the checksums
  pak.py extract FILE FOLDER   unpacks it into a new folder

src/installer/README.md describes the format."""
import argparse
from pathlib import Path, PurePosixPath
import struct
import sys
import time
import zlib

from sdfs_image import timestamp

MAGIC = b'SDOSPAK1'
HEAD = struct.Struct('<8s4IQ16s12x')
ENTRY = struct.Struct('<BBHI8s8s8sQH')
END, FOLDER, FILE = 0, 1, 2
PIECE = 65536                   # the most in one piece of a file
ZEROS = 0x80000000              # in the size of a piece: only zeros, so they are not stored
DIRECTORY, ARCHIVE = 16, 32     # attributes, as on FAT


def checked(content):
    return content + struct.pack('<I', zlib.crc32(content))


def entry(kind, path, attributes, times, size, properties):
    name = path.encode('utf-8')
    if not name or len(name) > 1000 or path.startswith('/') or '..' in PurePosixPath(path).parts or '\0' in path:
        raise ValueError('Not a path for a PAK: ' + path)
    head = ENTRY.pack(kind, 0, len(properties), attributes, *times, size, len(name)) + name
    for key, value in properties.items():
        head += struct.pack('<HI', len(key.encode()), len(value)) + key.encode() + value
    if len(head) > PIECE:
        raise ValueError('Too many properties: ' + path)
    return struct.pack('<I', len(head)) + checked(head)


def write(output, volume, label, properties=None):
    """volume: directories and files of volume_layout.Volume; properties: {path: {name: bytes}}."""
    properties = properties or {}
    folders = sorted(filter(None, volume.directories.values()), key=lambda p: (p.count('/'), p))
    files = sorted(volume.files.values())
    total, now = 0, timestamp(time.time_ns())
    with output.open('xb') as target:
        target.write(bytes(HEAD.size + 4))
        for path in folders:
            target.write(entry(FOLDER, path, DIRECTORY, (now,) * 3, 0, properties.get(path, {})))
        for path, source in files:
            status = Path(source).stat()
            modified = timestamp(status.st_mtime_ns)
            created = timestamp(getattr(status, 'st_birthtime_ns', status.st_mtime_ns))
            target.write(entry(FILE, path, ARCHIVE, (created, modified, modified), status.st_size, properties.get(path, {})))
            left = status.st_size
            with Path(source).open('rb') as incoming:
                while left:
                    piece = incoming.read(min(PIECE, left))
                    if not piece:
                        raise ValueError('File became shorter: ' + str(source))
                    empty = not piece.strip(b'\0')
                    target.write(struct.pack('<II', len(piece) | (ZEROS if empty else 0), zlib.crc32(piece)))
                    if not empty:
                        target.write(piece)
                    left -= len(piece)
            total += status.st_size
        head = struct.pack('<B', END)
        target.write(struct.pack('<I', len(head)) + checked(head))
        target.seek(0)
        target.write(checked(HEAD.pack(MAGIC, 1, len(folders) + len(files), len(folders), len(files), total, label.encode())))


def read(path):
    """First the head, then (kind, path, attributes, times, size, properties, pieces) for each entry."""
    with Path(path).open('rb') as source:
        def take(size):
            content = source.read(size)
            if len(content) != size:
                raise ValueError('The PAK ends too early')
            return content

        def verified(size):
            content = take(size)
            if struct.unpack('<I', take(4))[0] != zlib.crc32(content):
                raise ValueError('The PAK is damaged')
            return content

        def pieces(size):
            while size:
                length, crc = struct.unpack('<II', take(8))
                count = length & ~ZEROS
                if not 0 < count <= min(PIECE, size):
                    raise ValueError('The PAK is damaged')
                content = bytes(count) if length & ZEROS else take(count)
                if zlib.crc32(content) != crc:
                    raise ValueError('The PAK is damaged')
                size -= count
                yield content
        magic, version, entries, folders, files, total, label = HEAD.unpack(verified(HEAD.size))
        if magic != MAGIC or version != 1:
            raise ValueError('Not a PAK of this version')
        yield entries, folders, files, total, label.rstrip(b'\0').decode()
        while True:
            head = verified(struct.unpack('<I', take(4))[0])
            if head[0] == END:
                break
            kind, _, count, attributes, *times, size, length = ENTRY.unpack_from(head)
            at = ENTRY.size + length
            name, properties = head[ENTRY.size:at].decode(), {}
            for _ in range(count):
                key, value = struct.unpack_from('<HI', head, at)
                at += 6
                properties[head[at:at + key].decode()] = head[at + key:at + key + value]
                at += key + value
            content = pieces(size)
            yield kind, name, attributes, times, size, properties, content
            for _ in content:           # what the caller did not read
                pass


def shown(time):
    year, *rest = struct.unpack('<H6B', time)
    return '%04d-%02d-%02d %02d:%02d:%02d' % (year, *rest[:5]) if year else '-'


def extract(source, folder):
    folder.mkdir()
    for kind, name, *_, content in source:
        target = folder / name
        if '..' in target.parts or not target.resolve().is_relative_to(folder.resolve()):
            raise ValueError('The PAK has a path outside of it: ' + name)
        if kind == FOLDER:
            target.mkdir()
        else:
            with target.open('xb') as output:
                output.writelines(content)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('action', choices=('list', 'check', 'extract'))
    parser.add_argument('file', type=Path)
    parser.add_argument('folder', type=Path, nargs='?')
    args = parser.parse_args()
    if (args.action == 'extract') != (args.folder is not None):
        parser.error('extract, and only extract, needs a folder')
    source = read(args.file)
    _, folders, files, total, label = next(source)
    if args.action == 'extract':
        extract(source, args.folder)
    else:
        for kind, name, attributes, times, size, properties, _ in source:
            if args.action == 'list':
                extra = ''.join(' %s=%s' % (key, value.hex()) for key, value in properties.items())
                print('%-6s %10s  %02x  %s  %s%s' % ('folder' if kind == FOLDER else 'file', size if kind == FILE else '',
                                                     attributes, shown(times[1]), name, extra))
    print('%s: %d folders, %d files, %d bytes' % (label, folders, files, total))


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, struct.error) as error:
        print('PAK: ' + str(error), file=sys.stderr)
        sys.exit(1)
