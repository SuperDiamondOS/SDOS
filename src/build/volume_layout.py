#!/usr/bin/env python3
"""Package logical staging paths into an atomic, two-volume SDOS disk image."""
import argparse
from dataclasses import dataclass, field
import filecmp
import json
import os
from pathlib import Path, PurePosixPath
import shutil
import struct
import subprocess
import sys
import tempfile
from package_profiles import profile, profiles
from source_tree import apply_deletions

SECTOR_SIZE = 512
SECTORS_PER_MIB = 2048
SYSTEM_START = 2048
LABELS = {'sys': 'SDOS_SYS', 'data': 'SDOS_DATA'}
METADATA_DIRECTORY = '__sdos_vol__'
LEGACY_METADATA_DIRECTORY = 'sdos_vol'
SDFS_PARTITION_TYPE = 0x7f


@dataclass(frozen=True)
class DataFilesystem:
    kind: str = 'fat32'
    journal: bool = True
    compression: str = 'none'
    encryption: str = 'none'

    def __post_init__(self):
        if self.kind not in ('fat32', 'sdfs'):
            raise ValueError('SDOS_DATA_FS must be fat32 or sdfs')
        if type(self.journal) is not bool:
            raise ValueError('SDFS_JOURNAL must be 0 or 1')
        # FAT-only packaging must not depend on the optional SDFS host module.
        if self.compression not in ('none', 'rle'):
            raise ValueError('SDFS_COMPRESSION must be none or rle')
        if self.encryption not in ('none', 'aes256-gcm'):
            raise ValueError('SDFS_ENCRYPTION must be none or aes256-gcm')
        if self.kind != 'sdfs' and (self.compression != 'none' or self.encryption != 'none'):
            raise ValueError('SDFS_COMPRESSION and SDFS_ENCRYPTION require SDOS_DATA_FS=sdfs')

    @classmethod
    def from_environment(cls, environment=None):
        environment = os.environ if environment is None else environment
        journal = environment.get('SDFS_JOURNAL', '1')
        if journal not in ('0', '1'):
            raise ValueError('SDFS_JOURNAL must be 0 or 1')
        return cls(environment.get('SDOS_DATA_FS', 'fat32'), journal == '1',
                   environment.get('SDFS_COMPRESSION', 'none'),
                   environment.get('SDFS_ENCRYPTION', 'none'))

    @property
    def partition_type(self):
        return SDFS_PARTITION_TYPE if self.kind == 'sdfs' else 0x0c


def route_path(relative):
    """Return (volume, physical path), without changing logical source staging."""
    path = PurePosixPath(relative)
    if path.is_absolute() or '..' in path.parts or not path.parts:
        raise ValueError('Expected a relative staging path: ' + str(relative))
    for part in path.parts:
        if (part.endswith((' ', '.')) or any(ord(c) < 32 or c in '\\:*?"<>|' for c in part)):
            raise ValueError('Staging name cannot be represented faithfully on FAT: ' + str(relative))
    parts = list(path.parts)
    first = parts[0].casefold()
    volume = 'sys'
    if first == 'data':
        volume = 'data'
        parts.pop(0)
    elif first in ('home', 'programs'):
        volume = 'data'
    if parts and parts[0].casefold() in ('home', 'programs', METADATA_DIRECTORY, LEGACY_METADATA_DIRECTORY):
        parts[0] = parts[0].lower()
    if len(parts) > 1 and parts[0] == METADATA_DIRECTORY and parts[1].casefold() in ('links', 'perms'):
        parts[1] = parts[1].lower()
    return volume, '/'.join(parts)


@dataclass
class Volume:
    # Independently staged trees share a case-insensitive FAT root.
    directories: dict = field(default_factory=lambda: {'': ''})
    files: dict = field(default_factory=dict)

    def directory(self, name):
        if not name:
            return ''
        parent, _, leaf = name.rpartition('/')
        parent = self.directory(parent)
        name = '/'.join(filter(None, (parent, leaf)))
        key = name.casefold()
        if key in self.files:
            raise ValueError('File/directory collision: ' + name)
        return self.directories.setdefault(key, name)

    def add(self, name, source, *, replace=False):
        parent, _, leaf = name.rpartition('/')
        parent = self.directory(parent)
        name = '/'.join(filter(None, (parent, leaf)))
        key = name.casefold()
        if key in self.directories:
            raise ValueError('File/directory collision: ' + name)
        if key in self.files and not replace:
            previous = self.files[key][1]
            if filecmp.cmp(previous, source, shallow=False):
                return
            raise ValueError(f'Conflicting FAT paths: {previous} and {source} -> {name}')
        self.files[key] = (name, source)


def include_path(relative, licenses):
    key = relative.casefold()
    if key == 'noinclude' or key.startswith('noinclude/'):
        return False
    if key == 'sdos/setup' or key.startswith('sdos/setup/'):
        return False                # only on the medium of installer_image.py
    return licenses or not any(key == prefix or key.startswith(prefix + '/') for prefix in
                              ('sdos/licenses', 'sdos/programs/sdnode/licenses'))


def collect(filesystem, licenses=True, excluded=()):
    volumes = {name: Volume() for name in LABELS}
    excluded = tuple(p.casefold() for p in excluded)
    def walk_error(error):
        raise error
    for base, directories, files in os.walk(filesystem, followlinks=False, onerror=walk_error):
        directories.sort()
        files.sort()
        for name in directories[:] + files:
            source = Path(base) / name
            relative = source.relative_to(filesystem).as_posix()
            key = relative.casefold()
            if (not include_path(relative, licenses) or
                    any(key == p or key.startswith(p + '/') for p in excluded)):
                if name in directories:
                    directories.remove(name)
                continue
            if source.is_symlink():
                raise ValueError('Host symlinks cannot be represented on FAT: ' + str(source))
            volume, target = route_path(relative)
            if source.is_dir():
                volumes[volume].directory(target)
            elif source.is_file():
                if not target:
                    raise ValueError('The staged /data mountpoint must be a directory')
                volumes[volume].add(target, source)
            else:
                raise ValueError('Not a regular staging file: ' + str(source))
    volumes['sys'].directory('data')
    for name in ('home', 'programs', 'home/_system', 'home/root'):
        volumes['data'].directory(name)
    return volumes


def remote_debug(volumes, temporary):
    """SDOS_REMOTE_DEBUG=HOST[:PORT]: only for the image being made, so that no address gets into the sources."""
    host = os.environ.get('SDOS_REMOTE_DEBUG', '').strip()
    if not host:
        return
    if not all(c.isalnum() or c in '.-:' for c in host):
        raise ValueError('SDOS_REMOTE_DEBUG must be HOST or HOST:PORT')
    name, source = volumes['sys'].files['sdos/config/kernel.ini']
    temporary.mkdir(parents=True, exist_ok=True)
    changed = temporary / 'KERNEL.INI'
    changed.write_bytes(Path(source).read_bytes().rstrip() + b'\nremote_debug=' + host.encode('ascii') + b'\n')
    volumes['sys'].add(name, changed, replace=True)
    print('This image gives ' + host + ' its keyboard and screen (remote_debug). Do not pass it on.')


def absolute_path(value):
    return (isinstance(value, str) and value.startswith('/') and
            str(PurePosixPath(value)) == value and '..' not in PurePosixPath(value).parts and
            len(value.encode('utf-8')) < 1024 and not value.startswith('//') and
            not any(ord(c) < 32 or c in '\\":' for c in value) and
            not any(p.endswith((' ', '.')) for p in PurePosixPath(value).parts))


def permission_path(relative):
    """Infer a mount-local path and directory/file kind below the perms tree."""
    parts = PurePosixPath(relative).parts
    if (not parts or str(PurePosixPath(relative)) != relative or
            PurePosixPath(relative).is_absolute() or not parts[-1].lower().endswith('.json')):
        raise ValueError('Invalid mirrored permission filename: ' + relative)
    directory = parts[-1].lower() == '.json'
    path_parts = parts[:-1] if directory else (*parts[:-1], parts[-1][:-5])
    path = '/' + '/'.join(path_parts)
    if not absolute_path(path):
        raise ValueError('Invalid mirrored permission path: ' + relative)
    return path, directory


def metadata_record(source, kind, inferred_path=None):
    def unique_object(pairs):
        record = {}
        for key, value in pairs:
            key = key.lower()
            if key in record:
                raise ValueError('Duplicate metadata key in ' + str(source))
            record[key] = value
        return record

    def rights(value):
        return (isinstance(value, dict) and not (value.keys() - {'read', 'write'}) and
                all(v is None or type(v) is bool for v in value.values()))

    if source.stat().st_size >= 16384:
        raise ValueError('Metadata exceeds kernel JSON size limit: ' + str(source))
    record = json.loads(source.read_text(encoding='utf-8'), object_pairs_hook=unique_object)
    if not isinstance(record, dict):
        raise ValueError('Expected a metadata object: ' + str(source))
    if kind == 'perms':
        if not absolute_path(inferred_path):
            raise ValueError('Permission metadata needs an inferred path: ' + str(source))
        if 'path' in record and (not absolute_path(record['path']) or
                                record['path'].casefold() != inferred_path.casefold()):
            raise ValueError('Permission path does not match metadata location: ' + str(source))
        record['path'] = inferred_path
    if not absolute_path(record.get('path')):
        raise ValueError('Metadata needs a canonical mount-relative path: ' + str(source))
    allowed = {'path', 'target'} if kind == 'links' else {'path', 'everyone', 'uid', 'guid', 'gid'}
    if record.keys() - allowed:
        raise ValueError('Unknown metadata fields: ' + str(source))
    if kind == 'links':
        target = record.get('target')
        if (record['path'] == '/' or not isinstance(target, str) or not target or
                len(target.encode('utf-8')) >= 1024 or any(ord(c) < 32 or c in '\\"' for c in target)):
            raise ValueError('Invalid link target or root link: ' + str(source))
    else:
        if 'everyone' in record and not rights(record['everyone']):
            raise ValueError('Invalid everyone rights: ' + str(source))
        if 'guid' in record and 'gid' in record:
            raise ValueError('Use guid or its gid alias, not both: ' + str(source))
        rule_count = int('everyone' in record)
        for key in ('uid', 'guid', 'gid'):
            ids = record.get(key, {})
            if not isinstance(ids, dict):
                raise ValueError('Expected numeric ID map: ' + str(source))
            seen = set()
            for identity, value in ids.items():
                if (not identity or not all('0' <= c <= '9' for c in identity) or
                        len(identity) >= 16 or int(identity) > 0xffffffff or not rights(value)):
                    raise ValueError('Invalid numeric ID or rights: ' + str(source))
                if int(identity) in seen:
                    raise ValueError('Duplicate numeric ID: ' + str(source))
                seen.add(int(identity))
                rule_count += 1
        if rule_count > 64:
            raise ValueError('Metadata exceeds kernel rule count: ' + str(source))
    return record


def add_metadata(volumes, temporary):
    read_only = {'read': True, 'write': False}
    private = {'read': False, 'write': False}
    owner = {'read': True, 'write': True}
    defaults = {
        'sys': {
            'links/home.json': {'path': '/home', 'target': '/data/home'},
            'links/programs.json': {'path': '/programs', 'target': '/data/programs'},
            'perms/.json': {'everyone': read_only},
        },
        'data': {
            'perms/.json': {'everyone': read_only},
            'perms/home/.json': {'everyone': read_only},
            'perms/home/_system/.json': {'everyone': private, 'uid': {'0': owner}},
            'perms/home/root/.json': {'everyone': private, 'uid': {'1': owner}},
        },
    }
    for name, volume in volumes.items():
        records = {'links': set(), 'perms': set()}
        for target in (*volume.directories.values(), *(entry[0] for entry in volume.files.values())):
            parts = target.casefold().split('/')
            if parts[0] == LEGACY_METADATA_DIRECTORY:
                raise ValueError('Legacy staged sdos_vol metadata is not supported; migrate explicitly to '
                                 + METADATA_DIRECTORY + ': ' + target)
            if parts[0] != METADATA_DIRECTORY:
                continue
            is_directory = target.casefold() in volume.directories
            if ((len(parts) > 1 and parts[1] not in records) or
                    (len(parts) > 2 and parts[1] == 'links' and (is_directory or len(parts) != 3)) or
                    (not is_directory and (len(parts) < 3 or not parts[-1].endswith('.json')))):
                raise ValueError('Unexpected metadata entry: ' + target)
        for kind in records:
            volume.directory(METADATA_DIRECTORY + '/' + kind)
        for target, source in volume.files.values():
            parts = target.split('/')
            if parts[0].casefold() != METADATA_DIRECTORY:
                continue
            kind = parts[1].casefold()
            inferred = None
            if kind == 'perms':
                inferred, directory = permission_path('/'.join(parts[2:]))
                key = inferred.lstrip('/').casefold()
                if ((directory and key in volume.files) or
                        (not directory and key in volume.directories)):
                    raise ValueError('Permission filename disagrees with staged file/directory kind: ' + target)
            record = metadata_record(source, kind, inferred)
            path = record['path'].casefold()
            if name == 'sys' and (path == '/data' or path.startswith('/data/')):
                raise ValueError('System metadata cannot govern /data; use data/'
                                 + METADATA_DIRECTORY + ': ' + str(source))
            if path in records[kind]:
                raise ValueError('Duplicate metadata path in ' + name + ': ' + record['path'])
            records[kind].add(path)
        for relative, record in defaults[name].items():
            kind, local = relative.split('/', 1)
            path = permission_path(local)[0] if kind == 'perms' else record['path']
            if path.casefold() in records[kind]:
                continue
            target = METADATA_DIRECTORY + '/' + relative
            if target.casefold() in volume.files:
                raise ValueError('Reserved metadata filename has a different path: ' + target)
            source = temporary / name / relative
            source.parent.mkdir(parents=True, exist_ok=True)
            source.write_text(json.dumps(record, separators=(',', ':')) + '\n', encoding='utf-8')
            volume.add(target, source)
            records[kind].add(path.casefold())
        if sum(map(len, records.values())) > 1024:
            raise ValueError('Metadata exceeds kernel 1024-record volume limit: ' + name)
        permissions = METADATA_DIRECTORY + '/perms'
        directories = sum(key == permissions or key.startswith(permissions + '/')
                          for key in volume.directories)
        if directories > 1024:
            raise ValueError('Metadata exceeds kernel 1024-directory permission limit: ' + name)
        mount = '' if name == 'sys' else '/data'
        for target in (*volume.directories.values(), *(entry[0] for entry in volume.files.values())):
            if target.casefold().startswith(METADATA_DIRECTORY + '/'):
                if len((mount + '/' + target).encode('utf-8')) >= 1024:
                    raise ValueError('Metadata exceeds kernel 1024-byte path limit: ' + target)


def geometry(system_size_mb, data_size_mb, mode):
    for label, size in (('SDOS_FS_SIZE_MB', system_size_mb), ('SDOS_DATA_SIZE_MB', data_size_mb)):
        # Smaller forced-FAT32 filesystems lack the FAT32 minimum cluster count.
        if type(size) is not int or size < 33:
            raise ValueError(label + ' must be an integer of at least 33 MiB for FAT32')
    system_sectors = system_size_mb * SECTORS_PER_MIB
    data_sectors = data_size_mb * SECTORS_PER_MIB
    data_start = SYSTEM_START + system_sectors
    total = data_start + data_sectors
    if total > 0x100000000:
        raise ValueError('Disk layout exceeds the MBR 32-bit LBA limit')
    if profile(mode).get('capacity_power_of_two', False):
        total = 1 << (total - 1).bit_length()
    return ((SYSTEM_START, system_sectors), (data_start, data_sectors)), total


def check_inputs(dist, mode, system_size_mb, data_size_mb, data_config=None):
    data_config = DataFilesystem.from_environment() if data_config is None else data_config
    if not isinstance(data_config, DataFilesystem):
        raise ValueError('Expected validated data-filesystem configuration')
    geometry(system_size_mb, data_size_mb, mode)
    if not (dist / 'filesystem').is_dir():
        raise ValueError('Missing filesystem tree: ' + str(dist / 'filesystem'))
    selected = profile(mode)
    required = selected['required']
    for relative in required:
        if not (dist / relative).is_file():
            raise ValueError('Missing build artifact: ' + str(dist / relative))
    if 'mbr_template' in selected:
        mbr = (dist / selected['mbr_template']).read_bytes()
        if len(mbr) != 512 or mbr[510:] != b'\x55\xaa':
            raise ValueError('MBR boot record must be 512 bytes with a boot signature')
        if any(mbr[440:446]):
            raise ValueError('MBR template must reserve bytes 440..445 for disk identity')
    if 'reserved_payload' in selected:
        size = (dist / selected['reserved_payload']).stat().st_size
        if not 0 < size <= 127 * SECTOR_SIZE:
            raise ValueError('BOOT2 must occupy 1 to 127 sectors')
    if data_config.kind == 'sdfs':
        from sdfs_image import validate_host_tools, validate_password
        validate_host_tools()
        if data_config.encryption != 'none':
            validate_password(bootable=True)


def run(*args):
    subprocess.run(list(map(str, args)), check=True, stdin=subprocess.DEVNULL,
                   stdout=subprocess.DEVNULL)


def progress(label, current, total):
    total = max(total, 1)
    current = min(current, total)
    filled = current * 32 // total
    print(f'\r{label:<30} [{"#" * filled}{"-" * (32 - filled)}] '
          f'{current * 100 // total:3d}%', end='\n' if current == total else '', flush=True)


def populate(image, volume, size, start, label):
    progress(label + ' allocation', 0, 1)
    with image.open('xb') as output:
        output.truncate(size * SECTOR_SIZE)
    progress(label + ' allocation', 1, 1)
    progress(label + ' FAT32 format', 0, 1)
    run('mkfs.fat', '-F', '32', '-n', label, '-h', start, image)
    progress(label + ' FAT32 format', 1, 1)
    directories = sorted(filter(None, volume.directories.values()), key=lambda p: (p.count('/'), p.casefold()))
    progress(label + ' directories', 0, len(directories))
    for index, directory in enumerate(directories, 1):
        run('mmd', '-i', image, '::/' + directory)
        progress(label + ' directories', index, len(directories))
    if not directories:
        progress(label + ' directories', 1, 1)
    files = sorted(volume.files.values())
    progress(label + ' files', 0, len(files))
    for index, (target, source) in enumerate(files, 1):
        # Planning resolves every collision, so do not silently overwrite files.
        run('mcopy', '-i', image, source, '::/' + target)
        progress(label + ' files', index, len(files))
    if not files:
        progress(label + ' files', 1, 1)


def write_disk(image, partitions, total, partition_images, dist, mode, data_config=None):
    data_config = DataFilesystem() if data_config is None else data_config
    if not isinstance(data_config, DataFilesystem):
        raise ValueError('Expected validated data-filesystem configuration')
    if len(partitions) != 2 or len(partition_images) != 2:
        raise ValueError('Expected exactly one system partition and one data partition')
    for (start, size), source in zip(partitions, partition_images):
        if start < 1 or size < 1 or start + size > total:
            raise ValueError('Partition lies outside the disk image')
        if source.is_symlink() or not source.is_file() or source.stat().st_size != size * SECTOR_SIZE:
            raise ValueError('Partition image does not match the planned size: ' + str(source))
    selected = profile(mode)
    mbr = bytearray(512)
    if 'mbr_template' in selected:
        mbr[:440] = (dist / selected['mbr_template']).read_bytes()[:440]
    struct.pack_into('<I', mbr, 440, int.from_bytes(os.urandom(4), 'little') or 1)
    for index, (start, size) in enumerate(partitions):
        struct.pack_into('<B3sB3sII', mbr, 446 + index * 16,
                         0x80 if index == 0 else 0, b'\xfe\xff\xff',
                         0x0c if index == 0 else data_config.partition_type,
                         b'\xfe\xff\xff', start, size)
    mbr[510:] = b'\x55\xaa'
    with image.open('xb') as output:
        output.truncate(total * SECTOR_SIZE)
        output.write(mbr)
        if 'reserved_payload' in selected:
            output.write((dist / selected['reserved_payload']).read_bytes())
        for (start, size), source in zip(partitions, partition_images):
            output.seek(start * SECTOR_SIZE)
            done = 0
            progress('Embedding ' + source.stem, 0, size * SECTOR_SIZE)
            with source.open('rb') as incoming:
                while chunk := incoming.read(8 * 1024 * 1024):
                    output.write(chunk)
                    done += len(chunk)
                    progress('Embedding ' + source.stem, done, size * SECTOR_SIZE)
        output.flush()
        os.fsync(output.fileno())


def package(dist, mode, system_size_mb=64, data_size_mb=64, licenses=True, data_config=None):
    data_config = DataFilesystem.from_environment() if data_config is None else data_config
    dist = Path(dist).resolve()
    check_inputs(dist, mode, system_size_mb, data_size_mb, data_config)
    selection = dist / 'build-selection.json'
    if selection.is_file():
        apply_deletions(dist / 'filesystem', json.loads(selection.read_text()).get('deletions', []))
    partitions, total = geometry(system_size_mb, data_size_mb, mode)
    selected = profile(mode)
    output = dist / selected['output']
    if output.is_symlink() or (output.exists() and not output.is_file()):
        raise ValueError('Output must be a regular dist image: ' + str(output))
    volumes = collect(dist / 'filesystem', licenses, selected.get('staging_excludes', []))
    for name, incoming in selected.get('system_files', {}).items():
        volumes['sys'].add(name, dist / incoming, replace=True)
    if licenses:
        for name, incoming in selected.get('license_files', {}).items():
            if not (dist / incoming).is_file():
                raise ValueError('Missing selected firmware notice; rebuild first: ' + str(dist / incoming))
            volumes['sys'].add(name, dist / incoming, replace=True)
    # Same-filesystem temporary output makes replacement atomic. No device,
    # mount, loopback, or in-place write to the old image is ever needed.
    with tempfile.TemporaryDirectory(prefix='.volume-package-', dir=dist) as directory:
        temporary = Path(directory)
        add_metadata(volumes, temporary / 'metadata')
        remote_debug(volumes, temporary / 'config')
        images = []
        for (name, volume), (start, size) in zip(volumes.items(), partitions):
            image = temporary / (name + '.img')
            print('Creating ' + LABELS[name] + '...', flush=True)
            if name == 'data' and data_config.kind == 'sdfs':
                from sdfs_image import populate as populate_sdfs
                populate_sdfs(image, volume, size, LABELS[name], data_config.journal, progress,
                              compression=data_config.compression, encryption=data_config.encryption)
            else:
                populate(image, volume, size, start, LABELS[name])
            images.append(image)
        image = temporary / 'disk.img'
        write_disk(image, partitions, total, images, dist, mode, data_config)
        os.replace(image, output)
    print('Packaged ' + str(output))
    for name, (start, size) in zip(LABELS, partitions):
        filesystem = data_config.kind.upper() if name == 'data' else 'FAT32'
        print(f'  LBA {start}: {size // SECTORS_PER_MIB} MiB {filesystem} {LABELS[name]}')
    if data_config.kind == 'sdfs':
        print(f'  Experimental SDFS MBR type: 0x{SDFS_PARTITION_TYPE:02X}; '
              f'journal={int(data_config.journal)}, compression={data_config.compression}, '
              f'encryption={data_config.encryption}')
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dist', required=True, type=Path)
    parser.add_argument('--mode', required=True, choices=sorted(profiles()))
    parser.add_argument('--system-size-mb', type=int, default=64)
    parser.add_argument('--data-size-mb', type=int, default=64)
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    licenses = os.environ.get('LICENSES', '1')
    if licenses not in ('0', '1'):
        raise ValueError('LICENSES must be 0 or 1')
    data_config = DataFilesystem.from_environment()
    if args.check:
        check_inputs(args.dist, args.mode, args.system_size_mb, args.data_size_mb, data_config)
    else:
        package(args.dist, args.mode, args.system_size_mb, args.data_size_mb, licenses != '0', data_config)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print('Packaging failed: ' + str(error), file=sys.stderr)
        sys.exit(1)
