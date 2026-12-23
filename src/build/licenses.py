"""Selection-aware notice collection. This module never invokes a compiler."""
import argparse
import json
import os
from pathlib import Path, PurePosixPath
import shutil
import sys

WARNING = ('WARNING: LICENSES=0 is for private test images only; do not redistribute '
           'without all required upstream notices and other license obligations.')
COMPILE_SUFFIXES = {'.c', '.cc', '.cpp', '.cxx', '.h', '.hpp', '.s', '.asm', '.inc',
                    '.o', '.a', '.so', '.dll', '.exe', '.py', '.pyc', '.sh', '.ld',
                    '.js', '.ts', '.rs', '.go', '.obj', '.lib', '.bin', '.elf', '.img', '.wasm'}


def in_licenses(path):
    return any(part.lower() == 'licenses' for part in Path(path).parts)


def enabled(value=None):
    value = os.environ.get('LICENSES', '1') if value is None else value
    if value not in ('0', '1'):
        raise ValueError('LICENSES must be 0 or 1')
    if value == '0':
        print(WARNING, file=sys.stderr)
    return value == '1'


def write_json(path, value):
    path = Path(path)
    data = json.dumps(value, indent=2, sort_keys=True) + '\n'
    if path.is_file() and path.read_text(encoding='utf-8') == data:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = path.with_name(path.name + '.new')
    temp.write_text(data, encoding='utf-8')
    os.replace(temp, path)


def safe_relative(value):
    path = PurePosixPath(value)
    if (not value or '\\' in value or ':' in value or path.is_absolute()
            or '..' in path.parts or str(path) != value):
        raise ValueError('Invalid license path: ' + str(value))
    return path


class Collector:
    def __init__(self, root, arch, board=None):
        self.root = Path(os.environ.get('SDOS_PROJECT_ROOT', root)).resolve()
        self.source_root = Path(os.environ.get('SDOS_SOURCE_ROOT', self.root / 'src')).resolve()
        self.arch, self.board = arch, board
        self.tree = {}
        self.vendors = set()
        self.scanned = set()
        self.metadata = {}
        self.destinations = set()
        self.notice_owners = set()

    def inside(self, path):
        # source_tree.py puts src outside the repository when its disk has no links.
        return path.is_relative_to(self.root) or path.is_relative_to(self.source_root)

    def local_path(self, path):
        path = Path(path)
        # Preserve dependency manifests written before the toolchain reorganization.
        if path == Path('src/build/libgcc'):
            path = Path('src/build/toolchain/libgcc')
        if not path.is_absolute() and path.parts and path.parts[0] == 'src':
            path = self.source_root.joinpath(*path.parts[1:])
        if not path.is_absolute() and len(path.parts) > 1 and path.parts[0] == 'vendor' and not (self.root / 'vendor' / path.parts[1]).exists():
            # An expansion brings its own vendor folder (source_tree.py).
            own = sorted((self.root / 'src_expansions').glob('*/vendor/' + path.parts[1]))
            if own:
                path = own[0].joinpath(*path.parts[2:])
        path = (self.root / path).resolve()
        if not self.inside(path):
            raise ValueError('License input escapes repository: ' + str(path))
        return path

    def notices(self, owner, destination, required=False):
        if (owner, destination) in self.notice_owners:
            return
        self.notice_owners.add((owner, destination))
        folder = owner / 'licenses'
        if not self.inside(folder.resolve()):
            raise ValueError('License folder escapes repository: ' + str(folder))
        files = sorted(p for p in folder.rglob('*') if p.is_file())
        if required and not files:
            raise ValueError('Missing upstream notices in ' + str(folder))
        for source in files:
            if not source.resolve().is_relative_to(folder.resolve()):
                raise ValueError('License symlink escapes its folder: ' + str(source))
            if source.stat().st_size == 0:
                raise ValueError('Empty license notice: ' + str(source))
            if source.suffix.lower() in COMPILE_SUFFIXES:
                raise ValueError('Compile/source file is not a notice: ' + str(source))
            name = destination + '/' + source.relative_to(folder).as_posix()
            safe_relative(name)
            if name in self.tree:
                continue
            if name.casefold() in self.destinations:
                raise ValueError('Case-insensitive license path collision: ' + name)
            self.destinations.add(name.casefold())
            self.tree[name] = source

    def vendor(self, name):
        if len(safe_relative(name).parts) != 1:
            raise ValueError('Invalid vendor folder: ' + name)
        if name in self.vendors:
            return
        owner = self.local_path(Path('vendor') / name)
        metadata = owner / 'vendor.json'
        if not metadata.is_file():
            raise ValueError('Missing vendor metadata: ' + str(metadata))
        data = json.loads(metadata.read_text(encoding='utf-8'))
        if data.get('license_directory') != 'licenses':
            raise ValueError('vendor.json must declare license_directory=licenses: ' + name)
        self.vendors.add(name)
        self.notices(owner, 'SDOS/LICENSES/vendor/' + name, required=True)
        self.dependencies(owner, owner)

    def dependencies(self, owner, source):
        cfg = owner / 'vendorcfg.json'
        if cfg not in self.metadata:
            self.metadata[cfg] = json.loads(cfg.read_text(encoding='utf-8')) if cfg.is_file() else {}
        for entry in self.metadata[cfg].get('vendors', []):
            for key in ('archs', 'boards', 'files'):
                if key in entry and (not isinstance(entry[key], list)
                                     or not all(isinstance(v, str) for v in entry[key])):
                    raise ValueError(f'{cfg}: {key} must be a string list')
            if 'archs' in entry and self.arch not in entry['archs']:
                continue
            if 'boards' in entry and self.board not in entry['boards']:
                continue
            if 'files' in entry:
                patterns = [str(safe_relative(p)) for p in entry['files']]
                if not any(source.relative_to(owner).match(p) for p in patterns):
                    continue
            self.vendor(entry['folder'])

    def add(self, source):
        source = self.local_path(source)
        if source in self.scanned or in_licenses(source):
            return
        self.scanned.add(source)
        rel = (Path('src') / source.relative_to(self.source_root)
               if source.is_relative_to(self.source_root) else source.relative_to(self.root))
        if rel.parts and rel.parts[0] == 'vendor' and len(rel.parts) > 1:
            self.vendor(rel.parts[1])
            return
        if len(rel.parts) > 3 and rel.parts[0] == 'src_expansions' and rel.parts[2] == 'vendor':
            self.vendor(rel.parts[3])
            return
        if not rel.parts or rel.parts[0] != 'src':
            return
        owner = source if source.is_dir() else source.parent
        while owner != self.source_root.parent:
            self.dependencies(owner, source)
            relative = (Path('src') / owner.relative_to(self.source_root)).as_posix()
            if relative.startswith('src/files/'):
                destination = 'SDOS/LICENSES/files/' + relative[len('src/files/'):]
            else:
                destination = 'SDOS/LICENSES/files/' + relative
            self.notices(owner, destination)
            owner = owner.parent

    def collect(self, inputs):
        for source in sorted(set(map(str, inputs))):
            self.add(source)
        return self.tree


def managed_license(name):
    # The second prefix is the pre-migration static SDNode notice location.
    return name.startswith(('SDOS/LICENSES/', 'SDOS/PROGRAMS/SDNODE/LICENSES/'))


def copy_notice(source, destination):
    data = source.read_bytes()
    if destination.is_file() and destination.read_bytes() == data:
        return
    destination.parent.mkdir(parents=True, exist_ok=True)
    temp = destination.with_name(destination.name + '.new')
    shutil.copyfile(source, temp)
    os.replace(temp, destination)


def sync(root, filesystem, out, groups, arch, board, use_licenses=True, save_inputs=True):
    """Prune only manifest-owned notices, leaving user-added files untouched."""
    filesystem, out = Path(filesystem), Path(out)
    inputs = [source for sources in groups.values() for source in sources]
    collector = Collector(root, arch, board)
    tree = collector.collect(inputs) if use_licenses else {}
    manifest = out / 'license-manifest.json'
    old = json.loads(manifest.read_text(encoding='utf-8')) if manifest.exists() else []
    legacy = out / 'filesystem-manifest.json'
    if legacy.exists():
        old += [p for p in json.loads(legacy.read_text(encoding='utf-8')) if managed_license(p)]
    for name in set(old) - set(tree):
        safe_relative(name)
        if not managed_license(name):
            raise ValueError('Invalid managed license output: ' + name)
        target = filesystem / name
        if not target.resolve().is_relative_to(filesystem.resolve()):
            raise ValueError('License output escapes filesystem: ' + name)
        if target.is_file():
            target.unlink()
        parent = target.parent
        while parent != filesystem and managed_license(parent.relative_to(filesystem).as_posix() + '/'):
            try:
                parent.rmdir()
            except OSError:
                break
            parent = parent.parent
    for name, source in sorted(tree.items()):
        destination = filesystem / name
        if not destination.resolve().is_relative_to(filesystem.resolve()):
            raise ValueError('License output escapes filesystem: ' + name)
        copy_notice(source, destination)
    write_json(manifest, sorted(tree))
    if save_inputs:
        write_json(out / 'license-inputs.json', {'arch': arch, 'board': board, 'groups': groups})
    return tree


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--arch', required=True, choices=['i686', 'x86_64', 'arm32'])
    parser.add_argument('--board')
    args = parser.parse_args()
    root = Path(os.environ.get('SDOS_PROJECT_ROOT', Path(__file__).resolve().parents[2]))
    suffix = Path(args.arch)
    if args.arch == 'arm32':
        board = args.board or 'virt'
        if board not in ('virt', 'rpi1b+'):
            raise ValueError('Unsupported ARM board: ' + board)
        suffix /= board
    else:
        board = None
        if args.board:
            raise ValueError('--board requires arm32')
    from build_paths import build_root, dist_root
    out = root / build_root() / 'obj' / suffix
    filesystem = root / dist_root() / suffix / 'filesystem'
    state = out / 'license-inputs.json'
    use_licenses = enabled()
    if not state.is_file():
        if use_licenses:
            raise ValueError('No installed license dependency manifest; run a full build once first')
        sync(root, filesystem, out, {}, args.arch, board,
             False, save_inputs=False)
        print('License filesystem disabled; no dependency manifest was fabricated')
        return
    data = json.loads(state.read_text(encoding='utf-8'))
    if data['arch'] != args.arch or data['board'] != board:
        raise ValueError('License dependency manifest target mismatch')
    tree = sync(root, filesystem, out, data['groups'],
                args.arch, board, use_licenses)
    print(f'License filesystem: {len(tree)} notices ({suffix})')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError) as error:
        print('License packaging failed: ' + str(error), file=sys.stderr)
        sys.exit(1)
