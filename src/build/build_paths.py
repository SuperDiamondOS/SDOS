"""Where a build keeps its cache and staged output, and which compilers it uses.

TOOLCHAIN (or SDOS_TOOLCHAIN) selects the compilers:
  sdc  (default) SDOS's own SDC_C_COMPILER (sdcc) and SDC_ASM_COMPILER (sdcasm),
       built for Linux by ./sdcutils_build.sh. A file they cannot handle yet
       falls back to gcc/NASM, or clang for arm32 (SDC_STRICT=1 makes that an error instead), and
       <cache>/obj/<arch>/sdc-report.txt lists what each file used.
  gnu  gcc + NASM only
BUILD_CACHE is the cache folder: default "build", or "build_gnu" for gnu.
Staged output (filesystem, bootloaders, os.img) goes to dist/<arch> for the
default cache and to <BUILD_CACHE>/dist/<arch>, laid out the same way,
otherwise, so a gnu build never overwrites the normal one. Objects are in
<BUILD_CACHE>/obj; finished programs before staging are in <BUILD_CACHE>/cache
(build/dist for the default cache). Third-party vendor libraries stay shared
in build/vendor.
"""
import os
from pathlib import Path

TOOLCHAINS = ('sdc', 'gnu')


def toolchain():
    value = (os.environ.get('TOOLCHAIN') or os.environ.get('SDOS_TOOLCHAIN') or 'sdc').strip().lower()
    if value not in TOOLCHAINS:
        raise ValueError(f'Unknown TOOLCHAIN "{value}" (supported: {", ".join(TOOLCHAINS)})')
    return value


def build_root():
    return Path(os.environ.get('BUILD_CACHE') or ('build_gnu' if toolchain() == 'gnu' else 'build'))


def dist_root():
    root = build_root()
    return Path('dist') if root == Path('build') else root / 'dist'


def cache_root():
    root = build_root()
    return root / ('dist' if root == Path('build') else 'cache')
