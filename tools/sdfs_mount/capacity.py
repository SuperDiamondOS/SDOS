#!/usr/bin/env python3
"""Read-only SDFS capacity/inventory audit using the production host engine."""
import argparse
import hashlib
import json
from pathlib import Path
import stat
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'src/build'))
from sdfs_image import host_tool, inspect
from volume_layout import add_metadata, collect


def sha256(path):
    digest = hashlib.sha256()
    with path.open('rb') as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b''):
            digest.update(chunk)
    return digest.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path)
    parser.add_argument('--start', type=int, default=0, help='partition start in 512-byte sectors')
    parser.add_argument('--sectors', type=int, help='exact partition size in 512-byte sectors')
    parser.add_argument('--staging', type=Path, help='optional current filesystem staging root')
    parser.add_argument('--metadata-only', action='store_true',
                        help='skip full-image SHA-256 on slow hosts; verify source identity/size/timestamps only')
    args = parser.parse_args()
    status = args.image.lstat()
    if not stat.S_ISREG(status.st_mode) or args.start < 0:
        parser.error('image must be an ordinary non-symlink file and start must be nonnegative')
    sectors = args.sectors if args.sectors is not None else status.st_size // 512 - args.start
    if sectors <= 0 or status.st_size % 512 or (args.start + sectors) * 512 > status.st_size:
        parser.error('invalid sector-aligned image bounds')
    before = None if args.metadata_only else sha256(args.image)
    with tempfile.TemporaryDirectory(prefix='sdfs-capacity-') as name:
        scratch = Path(name)
        with host_tool(scratch) as tool:
            info = json.loads(inspect(tool, 'info', args.image, args.start, sectors))
            print('Bitmap capacity: total={} allocated={} free={} bytes'.format(
                  info['total_blocks'] * 4096, info['allocated_blocks'] * 4096,
                  info['free_blocks'] * 4096), file=sys.stderr, flush=True)
            records = [json.loads(line) for line in
                       inspect(tool, 'inventory', args.image, args.start, sectors).splitlines()]
        files = {row['path']: row['size'] for row in records if row['type'] == 1}
        report = {
            'image': str(args.image.resolve()), 'sha256': before,
            'source_check': 'metadata-only' if args.metadata_only else 'sha256-and-metadata',
            'start_sector': args.start, **info,
            'physical_bytes': sectors * 512,
            'logical_bytes': info['total_blocks'] * 4096,
            'allocated_bytes': info['allocated_blocks'] * 4096,
            'free_bytes': info['free_blocks'] * 4096,
            'file_count': len(files), 'file_bytes': sum(files.values()),
            'directory_count': 1 + sum(row['type'] == 2 for row in records),
            'largest_files': sorted(files.items(), key=lambda item: (-item[1], item[0]))[:20],
        }
        if args.staging:
            volumes = collect(args.staging)
            source_files = {'/' + target: source.stat().st_size
                            for target, source in volumes['data'].files.values()}
            add_metadata(volumes, scratch)
            planned = {'/' + target: source.stat().st_size
                       for target, source in volumes['data'].files.values()}
            report['current_staging'] = {
                'source_file_count': len(source_files), 'source_file_bytes': sum(source_files.values()),
                'with_generated_metadata_count': len(planned),
                'with_generated_metadata_bytes': sum(planned.values()),
                'image_only_paths': sorted(files.keys() - planned.keys()),
                'stage_only_paths': sorted(planned.keys() - files.keys()),
                'different_sizes': {path: {'image': files[path], 'stage': planned[path]}
                                    for path in sorted(files.keys() & planned.keys())
                                    if files[path] != planned[path]},
            }
    after_status = args.image.stat()
    if ((before is not None and sha256(args.image) != before) or
            (status.st_dev, status.st_ino, status.st_size, status.st_mtime_ns, status.st_ctime_ns) !=
            (after_status.st_dev, after_status.st_ino, after_status.st_size,
             after_status.st_mtime_ns, after_status.st_ctime_ns)):
        raise RuntimeError('source image changed during read-only capacity audit')
    report['source_metadata_unchanged'] = True
    if before is not None:
        report['source_hash_unchanged'] = True
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
