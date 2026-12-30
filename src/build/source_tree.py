"""Compose opt-in source overlays without modifying the checkout's src tree."""
from concurrent.futures import ThreadPoolExecutor
import filecmp
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

FOLDERS = ('files', 'static_files', 'bootldr', 'kernel/arch_specific', 'runtime', 'build')
# An expansion can be a git repository of its own.
REPOSITORY = ('.git', '.gitignore', '.gitattributes', '.github', 'LICENSE')
REQUIREMENTS = 'expansion_requirements.txt'   # for people: the other expansions this one needs
OWN_ENTRIES = ('vendor', 'build.sh', REQUIREMENTS, *REPOSITORY)   # used where they are, never copied over src
DELETE_FILES = ('delete_list.txt', 'deletion_list.txt')


def expansion_names(value):
    names = []
    for name in value.split(';'):
        name = name.strip()
        if not name:
            continue
        if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9_.+-]*', name) or name in ('.', '..'):
            raise ValueError('Invalid expansion name: ' + name)
        if name in names:
            raise ValueError('Duplicate expansion: ' + name)
        names.append(name)
    return names


def layers(root, names):
    result = [root / 'src']
    vendors = {}
    for name in names:
        folder = root / 'src_expansions' / name
        if folder.is_symlink() or not folder.is_dir():
            raise ValueError('Missing expansion directory (or symlink): ' + str(folder))
        for child in folder.iterdir():
            if child.name in DELETE_FILES or child.name.lower().startswith('readme') or child.name in ('build.sh', 'tools', REQUIREMENTS, *REPOSITORY):
                continue
            if child.name == 'vendor':
                for library in child.iterdir():
                    other = vendors.get(library.name) or root / 'vendor' / library.name
                    if library.is_symlink() or not library.is_dir() or other.exists():
                        raise ValueError('Expansion vendor folder is not a folder or already exists: ' + str(library))
                    vendors[library.name] = library
                continue
            if child.name == 'kernel':
                if any(p.name != 'arch_specific' for p in child.iterdir()):
                    raise ValueError('Expansions may override kernel/arch_specific, not kernel/core')
            elif child.name not in FOLDERS:
                raise ValueError('Unsupported expansion entry: ' + str(child))
        result.append(folder)
    return result


def link_vendors(root, view, folders):
    """view/vendor: links to the project's vendor folders and those of the expansions."""
    wanted = {p.name: p for source in (root, *folders) if (source / 'vendor').is_dir()
              for p in (source / 'vendor').iterdir()}
    target = view / 'vendor'
    if target.is_symlink():   # views made before expansions could have vendor folders
        target.unlink()
    target.mkdir(exist_ok=True)
    for old in target.iterdir():
        if not old.is_symlink():
            raise ValueError('Unexpected source-view entry: ' + str(old))
        if old.name not in wanted or Path(os.readlink(old)) != wanted[old.name]:
            old.unlink()
    for name, source in wanted.items():
        if not (target / name).is_symlink():
            (target / name).symlink_to(source, target_is_directory=source.is_dir())


def source_files(folder, skip=()):
    # scandir knows the type of an entry without another (on WSL slow) file access.
    pending = [('', folder)]
    while pending:
        prefix, base = pending.pop()
        with os.scandir(base) as entries:
            found = sorted(entries, key=lambda e: e.name)
        for entry in found:
            if entry.name in ('__pycache__', '.git') or (not prefix and entry.name in skip):
                continue
            if entry.is_symlink():
                raise ValueError('Source overlays do not accept symlinks: ' + entry.path)
            if entry.is_dir(follow_symlinks=False):
                pending.append((prefix + entry.name + '/', entry.path))
            elif entry.is_file(follow_symlinks=False) and not entry.name.endswith('.pyc'):
                yield prefix + entry.name, Path(entry.path)


def links_work(folder):
    """Whether this file system has symbolic links (exFAT and FAT do not)."""
    probe = folder / ('.link-test-%d' % os.getpid())
    try:
        probe.symlink_to('target')
    except OSError:
        return False
    probe.unlink()
    return True


def view_outside(root):
    """The place for source views when the project's own disk cannot hold them."""
    cache = Path(os.environ.get('XDG_CACHE_HOME') or Path.home() / '.cache')
    return cache / 'sdos-source-views' / hashlib.sha256(str(root).encode()).hexdigest()[:20]


def compose(root, names):
    root = Path(root).resolve()
    selected = layers(root, names)
    if not names:
        return root
    from build_paths import build_root, dist_root
    # The view links every top-level folder, so the selected cache must exist.
    for name in ('build', 'dist', 'vendor', *(p.parts[0] for p in (build_root(), dist_root()) if not p.is_absolute())):
        (root / name).mkdir(exist_ok=True)
    key = hashlib.sha256(';'.join(names).encode()).hexdigest()[:20]
    view = root / 'build/source_views' / key
    if not view.resolve().is_relative_to(root / 'build'):
        raise ValueError('Source-view cache escapes build directory')
    if not links_work(root / 'build'):
        view = view_outside(root) / key
    view.mkdir(parents=True, exist_ok=True)
    # Relative includes and existing build.conf paths continue to see a complete
    # project. Only src is copied; large vendor caches and outputs stay shared.
    for child in root.iterdir():
        if child.name in ('src', 'src_expansions', 'vendor', '.git', '.codex'):
            continue
        link = view / child.name
        if link.is_symlink():
            if link.resolve() != child.resolve():
                raise ValueError('Unexpected source-view link: ' + str(link))
        elif link.exists():
            raise ValueError('Unexpected source-view entry: ' + str(link))
        else:
            link.symlink_to(child, target_is_directory=child.is_dir())
    link_vendors(root, view, selected[1:])
    tree = {}
    for folder in selected:
        tree.update(source_files(folder, OWN_ENTRIES if folder != selected[0] else ()))
    # Lists are additive, rather than overridden by the last expansion.
    deletions = read_deletions(selected)
    source = view / 'src'
    source.mkdir(exist_ok=True)
    for name, previous in list(source_files(source)):
        if (name not in tree and name != 'delete_list.txt') or name == 'deletion_list.txt':
            previous.unlink()
    for directory in sorted((p for p in source.rglob('*') if p.is_dir()), key=lambda p: len(p.parts), reverse=True):
        if not any(directory.iterdir()):
            directory.rmdir()
    top = source.resolve()
    def refresh(item):
        name, incoming = item
        destination = source / name
        if not destination.resolve().is_relative_to(top):
            raise ValueError('Overlay escapes source view: ' + name)
        destination.parent.mkdir(parents=True, exist_ok=True)
        # copy2 keeps the time: same size and time is the same file, anything else is compared.
        if not destination.is_file() or not filecmp.cmp(incoming, destination):
            shutil.copy2(incoming, destination)
    with ThreadPoolExecutor(6) as pool:
        list(pool.map(refresh, ((n, p) for n, p in tree.items() if n not in DELETE_FILES)))
    (source / 'delete_list.txt').write_text('\n'.join(deletions) + '\n', encoding='utf-8')
    return view


def deletion_path(value):
    value = value.strip().replace('\\', '/')
    if value.startswith('//'):
        raise ValueError('Invalid deletion path: ' + value)
    value = value.lstrip('/').rstrip('/')
    parts = value.split('/')
    if (not value or any(p in ('', '.', '..') or p.endswith((' ', '.')) for p in parts)
            or any(ord(c) < 32 or c in ':*?"<>|' for c in value)):
        raise ValueError('Invalid deletion path: ' + value)
    return value


def read_deletions(folders):
    result = []
    for folder in folders:
        for name in DELETE_FILES:
            path = folder / name
            if not path.exists():
                continue
            for line in path.read_text(encoding='utf-8-sig').splitlines():
                if line.strip() and not line.lstrip().startswith('#'):
                    value = deletion_path(line)
                    if value not in result:
                        result.append(value)
    return result


def apply_deletions(filesystem, paths):
    filesystem = Path(filesystem)
    if filesystem.is_symlink():
        raise ValueError('Filesystem deletion root cannot be a symlink')
    filesystem = filesystem.resolve()
    targets = []
    # Validate the entire list before removing anything; reject symlink escapes.
    for name in paths:
        target = filesystem
        for part in deletion_path(name).split('/'):
            matches = [p for p in target.iterdir() if p.name.casefold() == part.casefold()] if target.is_dir() else []
            if len(matches) > 1:
                raise ValueError('Ambiguous case-insensitive deletion: ' + name)
            target = matches[0] if matches else target / part
        if not target.resolve().is_relative_to(filesystem) or target.resolve() == filesystem:
            raise ValueError('Deletion escapes filesystem: ' + name)
        if target.is_symlink() or any(p.is_symlink() for p in target.parents if p != filesystem and p.is_relative_to(filesystem)):
            raise ValueError('Deletion traverses a symlink: ' + name)
        targets.append(target)
    for target in targets:
        if target.is_dir():
            shutil.rmtree(target)
        elif target.is_file():
            target.unlink()
        else:
            continue
        print('Removed from filesystem: ' + target.relative_to(filesystem).as_posix(), flush=True)


def main():
    root = Path(__file__).resolve().parents[2]
    action, *args = sys.argv[1:]
    if action not in ('build', 'package'):
        raise ValueError('Expected build or package')
    names = expansion_names(os.environ.get('EXPANSIONS', ''))
    if action == 'package':
        arch = os.environ.get('ARCH', 'i686')
        suffix = Path(arch)
        if arch == 'arm32':
            suffix /= os.environ.get('BOARD', 'virt')
        from build_paths import dist_root
        state = root / dist_root() / suffix / 'build-selection.json'
        if state.is_file():
            installed = json.loads(state.read_text())['expansions']
            if 'EXPANSIONS' in os.environ and names != installed:
                raise ValueError('EXPANSIONS differs from the staged build; rebuild before packaging')
            names = expansion_names(';'.join(installed))
    view = compose(root, names)
    env = dict(os.environ, EXPANSIONS=';'.join(names), SDOS_PROJECT_ROOT=str(root),
               SDOS_SOURCE_ROOT=str(view / 'src'), SDOS_SOURCE_VIEW_ACTIVE='1')
    command = ([sys.executable, str(view / 'src/build/build.py')] if action == 'build'
               else ['sh', str(root / 'package.sh')])
    raise SystemExit(subprocess.call(command + args, cwd=view, env=env))


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError) as error:
        print('Source selection failed: ' + str(error), file=sys.stderr)
        sys.exit(1)
