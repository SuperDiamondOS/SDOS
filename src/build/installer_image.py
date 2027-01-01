#!/usr/bin/env python3
"""Makes dist/<arch>/installer.img or installer.iso: a medium that installs SDOS on a disk of another computer.

The medium is a small SDOS without a data volume. src/installer says what it is made of:
keep_list.txt (what stays of SDOS), static_files (on top of that) and src (the programs of the
installer). What gets installed is in two files of pak.py: SYSTEM.PAK and DATA.PAK. Only regular
files are written here, never a disk."""
import argparse
import fnmatch
import os
from pathlib import Path
import shutil
import sys
import tempfile

import iso_image
import pak
import volume_layout as layout

SOURCE = Path(os.environ.get('SDOS_SOURCE_ROOT', Path(__file__).resolve().parents[1])) / 'installer'
PROGRAMS = 'SDOS/INSTALLER/'
LOADER = PROGRAMS + 'LDR.BIN'
MEDIA_TYPES = ('img', 'iso')         # for a USB stick; for a CD, DVD or USB stick


def sizes(volume):
    """MiB that the files of a volume need, generously: clusters, folders, tables."""
    total = sum((source.stat().st_size + 8191) // 4096 for _, source in volume.files.values()) + len(volume.directories)
    return total * 4096 // 1048576 + 1


def keep_list(path):
    """The lines of keep_list.txt: /FOLDER/ with all that is in it, or /FILE; * and ? stand for other characters."""
    rules = []
    for number, line in enumerate(path.read_text(encoding='utf-8-sig').splitlines(), 1):
        line = line.split('#')[0].strip()
        if not line:
            continue
        if not line.startswith('/') or line == '/' or '..' in line.split('/') or '\\' in line:
            raise ValueError('%s, line %d: expected /FOLDER/ or /FILE, not "%s"' % (path.name, number, line))
        rules.append(line)
    return rules


def kept(system, rules):
    """The part of the system volume that the rules name."""
    result = layout.Volume()
    for rule in rules:
        pattern = rule[1:].casefold()
        whole, pattern = pattern.endswith('/'), pattern.rstrip('/')

        def matches(key):
            return fnmatch.fnmatchcase(key, pattern) or whole and fnmatch.fnmatchcase(key, pattern + '/*')
        folders = [name for key, name in system.directories.items() if whole and key and matches(key)]
        files = [entry for key, entry in system.files.items() if matches(key)]
        if not folders and not files:
            raise ValueError('keep_list.txt: there is no %s in this SDOS' % rule)
        for name in folders:
            result.directory(name)
        for name, source in files:
            result.add(name, source)
    return result


def add_folder(volume, folder):
    for path in sorted(folder.rglob('*')):
        if path.is_file() and not path.is_symlink():
            volume.add(path.relative_to(folder).as_posix(), path, replace=True)


def package(dist, licenses=True, media_type='img'):
    dist = Path(dist).resolve()
    selected = layout.profile('mbr')
    layout.check_inputs(dist, 'mbr', 64, 64, layout.DataFilesystem())
    rules = keep_list(SOURCE / 'keep_list.txt')
    with tempfile.TemporaryDirectory(prefix='.installer-package-', dir=dist) as directory:
        temporary = Path(directory)
        system = layout.collect(dist / 'filesystem', licenses, selected.get('staging_excludes', []))
        medium = kept(system['sys'], rules)
        layout.add_metadata(system, temporary / 'installed')
        for name, file in (('sys', 'SYSTEM.PAK'), ('data', 'DATA.PAK')):
            pak.write(temporary / file, system[name], layout.LABELS[name])
            print('%s: %d files, %.1f MiB' % (file, len(system[name].files), (temporary / file).stat().st_size / 1048576), flush=True)

        add_folder(medium, SOURCE / 'static_files')
        add_folder(medium, dist / 'installer')
        layout.add_metadata({'sys': medium, 'data': layout.Volume()}, temporary / 'medium')
        for link in ('home', 'programs'):       # they lead to the data volume
            del medium.files[('%s/links/%s.json' % (layout.METADATA_DIRECTORY, link)).casefold()]
        medium.directory('home')
        for file in ('SYSTEM.PAK', 'DATA.PAK'):
            medium.add(PROGRAMS + file, temporary / file)
        size = max(64, sizes(medium) + 16) * layout.SECTORS_PER_MIB
        image = temporary / 'sys.img'
        layout.populate(image, medium, size, layout.SYSTEM_START, layout.LABELS['sys'], iso_image.RESERVED if media_type == 'iso' else None)
        output = dist / ('installer.' + media_type)
        if media_type == 'iso':
            iso_image.write(temporary / output.name, image, layout.SYSTEM_START, dist)
        else:
            layout.write_disk(temporary / output.name, [(layout.SYSTEM_START, size)], layout.SYSTEM_START + size, [image], dist, 'mbr')
        if output.is_symlink() or (output.exists() and not output.is_file()):
            raise ValueError('Output must be a regular file: ' + str(output))
        os.replace(temporary / output.name, output)
    print('Packaged %s (%d MiB)' % (output, output.stat().st_size // 1048576))
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dist', required=True, type=Path)
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    if not (args.dist / 'installer' / LOADER).is_file():
        raise ValueError('There is no installer in %s: build SDOS first' % args.dist)
    if shutil.which('mkfs.fat') is None:
        raise ValueError('mkfs.fat is missing')
    media_type = os.environ.get('MEDIA_TYPE') or 'img'
    if media_type not in MEDIA_TYPES:
        raise ValueError('MEDIA_TYPE must be img or iso')
    if not args.check:
        package(args.dist, os.environ.get('LICENSES', '1') != '0', media_type)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, layout.subprocess.CalledProcessError) as error:
        print('Packaging failed: ' + str(error), file=sys.stderr)
        sys.exit(1)
