#!/usr/bin/env python3
"""Compile host adapters with the shared engine and complete crypto inputs."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'src/build'))
from sdfs_image import compile_host

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('output', type=Path)
parser.add_argument('--fixture-bits', choices=('32', '64'))
args = parser.parse_args()
os.environ.setdefault('HOST_CC', os.environ.get('CC', 'cc'))
sources = [ROOT / 'tools/sdfs_mount/image.c']
flags = ['-g', '-Werror', *shlex.split(os.environ.get('CFLAGS', ''))]
if args.fixture_bits:
    sources.append(ROOT / 'tests/sdfs_fuse_fixture.c')
    flags += ['-m' + args.fixture_bits, '-O1', '-fsanitize=address,undefined',
              '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
else:
    sources.append(ROOT / 'tools/sdfs_mount/main.c')
    flags += shlex.split(subprocess.check_output(['pkg-config', '--cflags', '--libs', 'fuse3'], text=True))
flags += shlex.split(os.environ.get('LDFLAGS', ''))
args.output.parent.mkdir(parents=True, exist_ok=True)
compile_host(args.output, sources, flags=flags, include_engine=not args.fixture_bits)
print('Built ' + str(args.output))
