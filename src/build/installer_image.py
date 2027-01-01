#!/usr/bin/env python3
"""Makes dist/<arch>/installer.img: a medium that installs SDOS on a disk of another computer.

The medium is a complete SDOS that starts /SDOS/SETUP/INSTALL.BIN instead of EZBOOT. What gets
installed lies in /INSTALL: SYSTEM.PAK (the used sectors of the system volume and the boot loader)
and DATA.PAK (the files of the data volume). src/files/SDOS/SETUP/INSTALL.BIN/README.md has the
format. Only regular files are written here, never a disk."""
import argparse
import os
from pathlib import Path
import shutil
import struct
import sys
import tempfile
import zlib

import sdfs_image
import volume_layout as layout

SETUP = 'SDOS/SETUP/INSTALL.BIN'
PIECE = 65536           # of a file in DATA.PAK
EXTENT = 2048           # sectors in one extent of SYSTEM.PAK
SETTINGS = {'startup': '/' + SETUP, 'internal_disks': 'write', 'installer': '1'}


def sizes(volume):
    """MiB that the files of a volume need, generously: clusters, folders, tables."""
    total = sum((source.stat().st_size + 8191) // 4096 for _, source in volume.files.values()) + len(volume.directories)
    return total * 4096 // 1048576 + 1


def used_sectors(image):
    """(first, count) of the parts of a FAT32 image that matter: everything before the clusters, and used clusters."""
    with image.open('rb') as source:
        boot = source.read(512)
        size, per_cluster, reserved, copies = struct.unpack_from('<HBHB', boot, 11)
        sectors, fat_size = struct.unpack_from('<II', boot, 32)
        if size != 512 or not per_cluster or not fat_size or boot[510:512] != b'\x55\xaa':
            raise ValueError('Unexpected FAT32 image: ' + str(image))
        data = reserved + copies * fat_size
        clusters = (sectors - data) // per_cluster
        source.seek(reserved * 512)
        fat = struct.unpack('<%dI' % (clusters + 2), source.read((clusters + 2) * 4))
    ranges = [[0, data]]
    for cluster in range(2, clusters + 2):
        if fat[cluster] & 0x0fffffff:
            first = data + (cluster - 2) * per_cluster
            if ranges[-1][0] + ranges[-1][1] == first:
                ranges[-1][1] += per_cluster
            else:
                ranges.append([first, per_cluster])
    return ranges


def pack_system(output, image, system_sectors, data_mib, mbr, boot2):
    """SYSTEM.PAK. The extents count from the start of the disk; the boot loader follows the boot sector."""
    boot2 += bytes(-len(boot2) % 512)
    extents = [(1, boot2)] if boot2 else []
    with image.open('rb') as source, output.open('xb') as target:
        planned = [(layout.SYSTEM_START + first + at, min(EXTENT, count - at), first + at)
                   for first, count in used_sectors(image) for at in range(0, count, EXTENT)]
        used = sum(count for _, count, _ in planned) + len(boot2) // 512
        code = mbr[:440] + bytes(72)
        target.write(b'SDOSSYS1' + struct.pack('<5I', len(planned) + len(extents), layout.SYSTEM_START, system_sectors, used, data_mib))
        target.write(code + struct.pack('<I', zlib.crc32(code)))

        def write(first, content):
            target.write(struct.pack('<3I', first, len(content) // 512, zlib.crc32(content)) + content)
        for first, content in extents:
            write(first, content)
        for first, count, place in planned:
            source.seek(place * 512)
            write(first, source.read(count * 512))


def pack_data(output, volume, temporary):
    """DATA.PAK: the import list of sdfs_image.py, with the contents of the files instead of their names."""
    plan = temporary / 'data.manifest'
    sdfs_image.manifest(plan, volume)
    records, kib = 0, 0
    with plan.open('rb') as source, output.open('xb') as target:
        def blob():
            return source.read(struct.unpack('<I', source.read(4))[0])

        def text(value):
            target.write(struct.pack('<I', len(value)) + value)
        if source.read(8) != b'SDFSMAN1':
            raise ValueError('Unexpected import list for the data volume')
        target.write(b'SDOSDAT1' + bytes(8))
        while (kind := source.read(1)) != b'\0':
            if kind not in (b'\1', b'\2', b'\3'):
                raise ValueError('Unexpected entry in the import list for the data volume')
            target.write(kind)
            text(blob())
            if kind == b'\2':
                content = Path(os.fsdecode(blob())).read_bytes()
                pieces = [content[at:at + PIECE] for at in range(0, len(content), PIECE)]
                target.write(struct.pack('<I', len(pieces)))
                for piece in pieces:
                    target.write(struct.pack('<II', len(piece), zlib.crc32(piece)) + piece)
                    kib += (len(piece) + 1023) // 1024
            elif kind == b'\3':
                text(blob())
                text(blob())
            records += 1
        target.seek(8)
        target.write(struct.pack('<II', records, kib))


def settings(source, target):
    """KERNEL.INI of the medium: the one of SDOS, except for SETTINGS."""
    lines = [line for line in source.read_text(encoding='utf-8').splitlines()
             if line.split('=')[0].strip().lower() not in (*SETTINGS, 'remote_debug')]
    target.write_text('\n'.join(lines + ['%s=%s' % item for item in SETTINGS.items()]) + '\n', encoding='utf-8')


def volumes_of(dist, selected, licenses, temporary):
    volumes = layout.collect(dist / 'filesystem', licenses, selected.get('staging_excludes', []))
    layout.add_metadata(volumes, temporary)
    return volumes


def package(dist, system_mib, licenses=True):
    dist = Path(dist).resolve()
    selected = layout.profile('mbr')
    program = dist / 'filesystem' / SETUP
    if not program.is_file():
        raise ValueError('There is no %s: build SDOS first' % program)
    layout.check_inputs(dist, 'mbr', 64, 64, layout.DataFilesystem())
    mbr = (dist / selected['mbr_template']).read_bytes()
    boot2 = (dist / selected['reserved_payload']).read_bytes()
    with tempfile.TemporaryDirectory(prefix='.installer-package-', dir=dist) as directory:
        temporary = Path(directory)
        installed = volumes_of(dist, selected, licenses, temporary / 'installed')
        needed = sizes(installed['sys'])
        system_mib = system_mib or max(512, needed * 2)
        if system_mib < needed + 32:
            raise ValueError('The system needs SDOS_FS_SIZE_MB of at least %d' % (needed + 32))
        print('The system volume on the installed disk has %d MiB, %d of them used.' % (system_mib, needed), flush=True)
        image, sectors = temporary / 'installed.img', system_mib * layout.SECTORS_PER_MIB
        layout.populate(image, installed['sys'], sectors, layout.SYSTEM_START, 'SDOS_SYS')
        pack_system(temporary / 'SYSTEM.PAK', image, sectors, max(128, sizes(installed['data']) * 2), mbr, boot2)
        image.unlink()
        pack_data(temporary / 'DATA.PAK', installed['data'], temporary)

        medium = volumes_of(dist, selected, licenses, temporary / 'medium')
        medium['data'] = layout.Volume()
        for name in ('home', 'programs', 'home/_system', 'home/root'):
            medium['data'].directory(name)
        layout.add_metadata(medium, temporary / 'medium-rights')
        name, source = medium['sys'].files['sdos/config/kernel.ini']
        settings(Path(source), temporary / 'KERNEL.INI')
        medium['sys'].add(name, temporary / 'KERNEL.INI', replace=True)
        medium['sys'].add(SETUP, program)
        for name in ('SYSTEM.PAK', 'DATA.PAK'):
            medium['sys'].add('INSTALL/' + name, temporary / name)
        partitions, total = layout.geometry(max(64, sizes(medium['sys']) + 32), 33, 'mbr')
        images = []
        for (name, volume), (start, size) in zip(medium.items(), partitions):
            images.append(temporary / (name + '.img'))
            layout.populate(images[-1], volume, size, start, layout.LABELS[name])
        layout.write_disk(temporary / 'installer.img', partitions, total, images, dist, 'mbr')
        output = dist / 'installer.img'
        if output.is_symlink() or (output.exists() and not output.is_file()):
            raise ValueError('Output must be a regular file: ' + str(output))
        os.replace(temporary / 'installer.img', output)
    print('Packaged %s (%d MiB)' % (output, output.stat().st_size // 1048576))
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dist', required=True, type=Path)
    parser.add_argument('--system-size-mb', type=int, default=0, help='system volume on the installed disk; 0: by itself')
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    if args.check:
        if not (args.dist / 'filesystem' / SETUP).is_file():
            raise ValueError('There is no installer in %s: build SDOS first' % args.dist)
        if shutil.which('mkfs.fat') is None:
            raise ValueError('mkfs.fat is missing')
        return
    package(args.dist, args.system_size_mb, os.environ.get('LICENSES', '1') != '0')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, layout.subprocess.CalledProcessError) as error:
        print('Packaging failed: ' + str(error), file=sys.stderr)
        sys.exit(1)
