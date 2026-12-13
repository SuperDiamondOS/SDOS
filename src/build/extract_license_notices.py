"""Refresh verbatim legal comment snapshots, without copying compilable sources."""
import argparse
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]
VENDORS = ('alx', 'bearssl', 'brcmsmac', 'helix-aac')
COMMENT = re.compile(r'\s*(/\*.*?\*/|//[^\n]*(?:\n\s*//[^\n]*)*)', re.S)
LEGAL = re.compile(r'copyright|SPDX-License|permission|license block|licensed', re.I)


def snapshots(root=ROOT):
    for name in VENDORS:
        folder = root / 'vendor' / name
        groups = {}
        for source in sorted(folder.rglob('*')):
            if source.suffix not in ('.c', '.h') or 'licenses' in source.parts:
                continue
            text = source.read_text(encoding='utf-8')
            offset = 0
            while True:
                match = COMMENT.match(text, offset)
                if not match:
                    break
                block = match[1]
                if LEGAL.search(block):
                    groups.setdefault(block, []).append(source.relative_to(folder).as_posix())
                offset = match.end()
        if not groups:
            raise ValueError('No upstream notices found: ' + name)
        data = 'Verbatim upstream legal comments; original source files are retained.\n'
        for block, sources in groups.items():
            data += '\nSources: ' + ', '.join(sources) + '\n\n' + block + '\n'
        yield folder / 'licenses/SOURCE-NOTICES.txt', data
    stb = root / 'vendor/stb/stb_sprintf.h'
    text = stb.read_text(encoding='utf-8')
    start = text.rfind('/*')
    end = text.index('*/', start) + 2
    block = text[start:end]
    if 'ALTERNATIVE A - MIT License' not in block or 'ALTERNATIVE B - Public Domain' not in block:
        raise ValueError('stb upstream license block changed')
    yield stb.parent / 'licenses/LICENSE.txt', block + '\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    for destination, data in snapshots():
        if args.check:
            if not destination.is_file() or destination.read_text(encoding='utf-8') != data:
                raise ValueError('Notice snapshot out of date: ' + str(destination))
        else:
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_text(data, encoding='utf-8')
        print(destination.relative_to(ROOT))


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        sys.exit(1)
