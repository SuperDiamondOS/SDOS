#!/usr/bin/env python3
"""One build graph/cache/filesystem installer for every SDOS architecture."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import fnmatch
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
sys.dont_write_bytecode = True
from licenses import enabled as licenses_enabled, in_licenses, managed_license, sync as sync_licenses
from source_tree import apply_deletions, read_deletions, expansion_names
from build_paths import build_root, cache_root, dist_root, toolchain

ROOT = Path(__file__).resolve().parents[2]
PROGRAMS = Path('src/files')            # below it, every program has the path it has in SDOS
INSTALLER = Path('src/installer/src')   # the same for what is only on the medium of the installer
OPT = shlex.split('-Os -fno-builtin -ffunction-sections -fdata-sections')
NO_SIMD = shlex.split('-mno-mmx -mno-sse -mno-sse2 -msoft-float -fno-tree-vectorize -DBR_AES_X86NI=0 -DBR_SSE2=0 -DBR_RDRAND=0')
KEYS = '''SDOS_MODE SDOS_ARCHS SDOS_LINKER SDOS_FIRST_OBJECT SDOS_EXTRA_CORE
SDOS_OUTPUT_FORMAT SDOS_OUTPUT_ALIASES SDOS_CFLAGS SDOS_NASM_FLAGS SDOS_LDFLAGS
SDOS_VENDOR SDOS_EXTRA_INPUTS SDOS_NO_SIMD SDOS_MAX_SIZE SDOS_USB_HOST_PROGIF
SDOS_USB_HOST_NAME SDOS_ARM_EXPORTS SDOS_ARM_DISABLED SDOS_HEADER
SDOS_EXCLUDE_SOURCES SDOS_OPTIMIZE SDOS_BOARDS SDOS_CXXFLAGS
SDOS_POSTLINK SDOS_POSTLINK_INPUTS SDOS_GENERATOR SDOS_RING SDOS_CAN_RING_3_IMPORT SDOS_I_LOVE_BSODS SDOS_FAST'''.split()

# Privilege metadata (x86). Libraries carry it in every KLIB export entry's
# flags word; x86_64 ELF apps in e_flags; i686 flat apps use a tagged entry.
KLIB_RING3 = 0x0001            # library code runs at the caller's ring 3
KLIB_RING3_IMPORT = 0x0002     # ring-0 library ring 3 code may import (via syscall)
KLIB_EXPORT_FLAGS = 0x001c     # of single functions, from header.asm (core/ring3/ring3.h)
ELF_RING_MAGIC = 0x53440000    # 'SD' in the high half of e_flags
ELF_RING3 = 0x0001
ELF_BSOD = 0x0004              # SDOS_I_LOVE_BSODS=1: faults halt the machine

# SYMBOLS="/SDOS/KERNEXT.BIN:ON;/PROGRAMS/*:ON;/PROGRAMS/BIG:NONE" builds the
# matching units with DWARF and installs /SDOS/SYMBOLS/<path>.SDSYM for each
# (src/build/sdsym.py). SOURCE_INCLUDE="/SDOS/*:H;/PROGRAMS/*:ALL" installs
# unit sources under /SDOS/SOURCE/<path>/: ALL every source file, H headers
# only, NONE nothing (default /SDOS/*:H). Patterns are image paths; "*" also
# matches "/", a plain path matches itself and everything below it, and a
# leading /SDOS may be omitted. The last matching rule wins.
SOURCE_SUFFIXES = {'.c', '.h', '.cpp', '.hpp', '.cc', '.cxx', '.asm', '.s', '.inc', '.ld', '.conf', '.py', '.js'}

def path_rules(value, modes, name):
    rules = []
    for item in (value or '').split(';'):
        item = item.strip()
        if not item:
            continue
        if ':' not in item:
            raise ValueError(f'{name}: "{item}" needs PATH:MODE ({"|".join(sorted(modes))})')
        pattern, mode = item.rsplit(':', 1)
        mode = mode.strip().upper()
        if mode not in modes:
            raise ValueError(f'{name}: unknown mode "{mode}" in "{item}" ({"|".join(sorted(modes))})')
        pattern = '/' + pattern.strip().strip('/')
        rules.append((pattern, mode))
    return rules

def rule_mode(rules, image, fallback):
    import fnmatch
    candidates = [image] + ([image[5:]] if image.startswith('/SDOS/') else [])
    mode = fallback
    for pattern, value in rules:
        wild = any(c in pattern for c in '*?[')
        for candidate in candidates:
            if (fnmatch.fnmatchcase(candidate, pattern) if wild else
                    candidate == pattern or candidate.startswith(pattern.rstrip('/') + '/')):
                mode = value
                break
    return mode

def image_subpath(image):
    """/SDOS/PROGRAMS/X.BIN -> PROGRAMS/X.BIN (the /SDOS prefix is implied)."""
    relative = image.lstrip('/')
    return relative[5:] if relative.startswith('SDOS/') else relative

def ring_settings(cfg, unit):
    ring = (cfg.get('SDOS_RING') or '0').strip()
    if ring not in ('0', '3'):
        raise ValueError(f'{unit}: SDOS_RING must be 0 or 3')
    importable = (cfg.get('SDOS_CAN_RING_3_IMPORT') or '0').strip() == '1'
    if importable and ring == '3':
        importable = False  # ring 3 libraries are always importable from ring 3
    if importable and unit.suffix != '.LIB':
        raise ValueError(f'{unit}: SDOS_CAN_RING_3_IMPORT only applies to libraries')
    return ring == '3', importable

def love_bsods(cfg, unit):
    """SDOS_I_LOVE_BSODS=1: a ring 0 app whose CPU faults halt the machine
    (the kernel exception screen) instead of stopping only the app."""
    value = (cfg.get('SDOS_I_LOVE_BSODS') or '0').strip()
    if value not in ('0', '1'):
        raise ValueError(f'{unit}: SDOS_I_LOVE_BSODS must be 0 or 1')
    if value == '1' and ring_settings(cfg, unit)[0]:
        raise ValueError(f'{unit}: SDOS_I_LOVE_BSODS needs SDOS_RING=0 (ring 3 faults never halt the machine)')
    if value == '1' and unit.suffix == '.LIB':
        raise ValueError(f'{unit}: SDOS_I_LOVE_BSODS only applies to apps')
    return value == '1'

def klib_table_offset(data):
    """File offset of the KLIB export table: 0 for flat images, else the
    allocated ELF section that starts at virtual address 0."""
    if data[:4] == b'KLIB':
        return 0
    if data[:4] != b'\x7fELF':
        return None
    import struct
    if data[4] == 2:
        shoff, = struct.unpack_from('<Q', data, 0x28)
        shentsize, shnum = struct.unpack_from('<HH', data, 0x3a)
        fields = lambda o: struct.unpack_from('<IIQQQQ', data, o)  # name,type,flags,addr,offset,size
    else:
        shoff, = struct.unpack_from('<I', data, 0x20)
        shentsize, shnum = struct.unpack_from('<HH', data, 0x2e)
        fields = lambda o: struct.unpack_from('<IIIIII', data, o)
    for i in range(shnum):
        _, kind, flags, addr, offset, size = fields(shoff + i * shentsize)
        if (flags & 2) and kind != 8 and addr == 0 and size >= 8 and data[offset:offset + 4] == b'KLIB':
            return offset
    return None

def stamp_ring(data, unit, ring3, importable, bsod=False):
    data = bytearray(data)
    if unit.suffix == '.LIB':
        table = klib_table_offset(data)
        if table is None:
            raise ValueError(f'{unit}: no KLIB export table to carry ring flags')
        count = int.from_bytes(data[table + 6:table + 8], 'little')
        bits = (KLIB_RING3 if ring3 else 0) | (KLIB_RING3_IMPORT if importable else 0)
        for i in range(count):
            at = table + 8 + i * 32 + 2
            own = data[at] & KLIB_EXPORT_FLAGS if importable and not ring3 else 0
            data[at:at + 2] = (bits | own).to_bytes(2, 'little')
    elif data[:4] == b'\x7fELF' and data[4] == 2:
        flags = ELF_RING_MAGIC | (ELF_RING3 if ring3 else 0) | (ELF_BSOD if bsod else 0)
        data[0x30:0x34] = flags.to_bytes(4, 'little')
    return bytes(data)

# Quoted and angle-bracket C includes, and NASM/GAS include or incbin with an
# optional label. Every compile is keyed on the files it can actually reach.
INCLUDE = re.compile(r'''^[ \t]*(?:#[ \t]*include[ \t]*"([^"\r\n]+)"|#[ \t]*include[ \t]*<([^>\r\n]+)>|(?:[\w.$?@]+:?[ \t]+)?[%.]?(include|incbin)[ \t]*["']([^"'\r\n]+)["'])''', re.M | re.I)
CACHE_SCHEMA = 'per-file-includes-1'

def words(value):
    return shlex.split(value or '')

def configuration(path, env):
    if not path.is_file():
        return {}
    # Existing package metadata is shell syntax, including ARCH-specific flags.
    script = '. "$1"\n' + '\n'.join('printf "%s\\0" "${' + key + '-}"' for key in KEYS)
    raw = subprocess.check_output(['sh', '-c', script, 'build.conf', str(path.resolve())], env=env)
    return dict(zip(KEYS, raw.decode().split('\0')))

def file_digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


class Builder:
    def __init__(self, arch, plan=False, board=None):
        self.arch = arch
        self.schema = json.loads(Path('src/build/targets.json').read_text())
        self.target = dict(self.schema['targets'][arch])
        self.board = (board or os.environ.get('BOARD') or 'virt') if arch == 'arm32' else None
        suffix = Path(arch)
        if self.board:
            boards = self.schema['arm_boards']
            if self.board not in boards:
                raise ValueError('Unsupported ARM BOARD: ' + self.board)
            selected = boards[self.board]
            self.target.update(selected)
            self.target['kernel_sources'] = self.schema['targets'][arch]['kernel_sources'] + selected['board_sources']
            suffix /= self.board
        elif board:
            raise ValueError('--board is only supported with --arch arm32')
        self.toolchain = toolchain()
        self.root = build_root()
        self.out = self.root / 'obj' / suffix
        self.cache = cache_root() / suffix
        self.dist = dist_root() / suffix
        self.sdc_report = []
        self.sdc_strict = os.environ.get('SDC_STRICT') == '1'
        self.sdc_off = None   # reason, while a unit is rebuilt without SDC (size limit)
        self.sdc_kernel_off = set()   # kernel sources moved to gcc to fit BOOT2
        self.sdc_fast = set()         # SDOS_FAST of the units: sources that need an optimizing compiler
        self.compiled = {}            # object path -> compile() arguments
        self.env = dict(os.environ, ARCH=arch, BOARD=self.board or '', SCRIPT_DIR=str(ROOT),
                        VENDOR_DIR=str(ROOT / 'vendor'), VENDOR_BUILD_DIR=str(ROOT / 'build/vendor'))
        self.digests = {}
        self.include_scans = {}
        self.include_results = {}
        self.include_resolved = {}
        self.include_searches = {}
        self.include_dirs = {}
        self.installed = {}
        self.boot_outputs = {}
        self.artifact_outputs = {}
        self.built = self.cached = 0
        self.vendor_results = {}
        self.flags = words(self.target['cflags'])
        self.cc, self.ld, self.objcopy, self.nm = 'gcc', 'ld', 'objcopy', 'nm'
        self.headers = sorted(p for p in Path('src').rglob('*.h') if not in_licenses(p))
        self.includes = ['-I' + str(p) for p in sorted({h.parent for h in self.headers})]
        self.includes += ['-I' + str(self.out / 'generated')]
        self.units, self.installer_units = [], []
        self.license_inputs = set()
        self.kernel_license_inputs = set()
        self.use_licenses = licenses_enabled()
        self.symbol_rules = path_rules(os.environ.get('SYMBOLS'), {'ON', 'NONE'}, 'SYMBOLS')
        self.source_rules = path_rules(os.environ.get('SOURCE_INCLUDE', '/SDOS/*:H'), {'ALL', 'H', 'NONE'}, 'SOURCE_INCLUDE')
        for unit in [*sorted(PROGRAMS.rglob('*')), *sorted(INSTALLER.rglob('*'))]:
            if in_licenses(unit) or not unit.is_dir() or unit.suffix not in ('.BIN', '.LIB'):
                continue
            cfg = configuration(unit / 'build.conf', self.env)
            if arch not in words(cfg.get('SDOS_ARCHS') or 'i686'):
                continue
            if arch == 'arm32' and cfg.get('SDOS_ARM_DISABLED') == '1':
                continue
            if arch == 'arm32' and cfg.get('SDOS_BOARDS') and self.board not in words(cfg['SDOS_BOARDS']):
                continue
            if cfg.get('SDOS_MODE') != 'kernel':
                (self.installer_units if unit.is_relative_to(INSTALLER) else self.units).append((unit, cfg))
        if not plan:
            self.out.mkdir(parents=True, exist_ok=True)
            self.cache.mkdir(parents=True, exist_ok=True)
            self.migrate_virt()
            if self.target['toolchain'] == 'llvm':
                self.llvm_tools()
            if self.toolchain == 'sdc':
                self.sdc_tools()
            self.run(['python3', 'src/runtime/generate_api_gates.py', str(self.out / 'generated/api_gates.h')])
            self.headers.append(self.out / 'generated/api_gates.h')
        # The shared -I list only changes where headers *can* be found. Cache
        # keys use the headers each source actually resolves instead, so one
        # edited or added header no longer invalidates every object.
        self.include_flags = set(self.includes)

    def migrate_virt(self):
        # The old unqualified ARM tree was exclusively QEMU virt. Copy it once
        # without deleting it or overwriting user-added files in the new tree.
        if self.board != 'virt':
            return
        marker = self.cache / '.legacy-virt-imported'
        if marker.exists():
            return
        old = Path('dist/arm32/filesystem')
        if old.is_dir():
            for source in old.rglob('*'):
                if source.is_file():
                    target = self.dist / 'filesystem' / source.relative_to(old)
                    if not target.exists():
                        target.parent.mkdir(parents=True, exist_ok=True)
                        shutil.copyfile(source, target)
            manifest = Path('build/obj/arm32/filesystem-manifest.json')
            if manifest.exists():
                shutil.copyfile(manifest, self.out / 'filesystem-manifest.json')
        old_ssl = Path('build/vendor/bearssl/arm32/libbearssl.a')
        new_ssl = old_ssl.parent / 'virt' / old_ssl.name
        if old_ssl.is_file() and not new_ssl.exists():
            new_ssl.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(old_ssl, new_ssl)
        marker.write_text('Legacy ARM32 artifacts belonged to QEMU virt only.\n')

    def run(self, command):
        subprocess.run([str(x) for x in command], check=True, env=self.env)

    def llvm_tools(self):
        self.run(['sh', 'src/build/toolchain/llvm_toolchain.sh'])
        folder = Path('/tmp') / f'sdos-llvm19-{os.getuid()}'
        self.env['LD_LIBRARY_PATH'] = str(folder / 'usr/lib/x86_64-linux-gnu') + ':' + self.env.get('LD_LIBRARY_PATH', '')
        binaries = folder / 'usr/lib/llvm-19/bin'
        if not (binaries / 'ld.lld').is_file():
            packages = Path('build/toolchains/llvm19/packages')
            candidates = list(packages.glob('lld-19_*.deb'))
            if not candidates:
                packages.mkdir(parents=True, exist_ok=True)
                subprocess.run(['apt-get', 'download', 'lld-19'], cwd=packages, check=True)
                candidates = list(packages.glob('lld-19_*.deb'))
            for package in candidates:
                self.run(['dpkg-deb', '-x', package, folder])
        self.cc = str(binaries / 'clang'); self.ld = str(binaries / 'ld.lld')
        self.objcopy = str(binaries / 'llvm-objcopy'); self.nm = str(binaries / 'llvm-nm')
        self.run(['sh', 'src/build/toolchain/arm_toolchain.sh'])
        self.arm_root = Path('/tmp') / f'sdos-arm-toolchain-{os.getuid()}'
        self.flags += ['-isystem', str(self.arm_root / 'usr/include/newlib')]
        self.arm_runtime = str(next((self.arm_root / 'usr/lib/gcc/arm-none-eabi').glob('*/libgcc.a')))

    def digest(self, paths):
        result = hashlib.sha256()
        paths = [Path(p) for p in paths]
        missing = [p for p in dict.fromkeys(paths) if p not in self.digests]
        # Several at once: opening a file on a WSL or network disk is slow, but mostly waiting.
        # Not many more: 16 in each of two builds made WSL stop answering for minutes.
        if len(missing) > 4:
            with ThreadPoolExecutor(6) as pool:
                self.digests.update(zip(missing, pool.map(file_digest, missing)))
        else:
            self.digests.update((p, file_digest(p)) for p in missing)
        for path in paths:
            result.update(str(path).encode()); result.update(self.digests[path].encode())
        return result.hexdigest()

    def cached_command(self, output, inputs, command, label):
        output = Path(output); output.parent.mkdir(parents=True, exist_ok=True)
        key = [str(x) for x in command if str(x) not in self.include_flags]
        signature = hashlib.sha256(json.dumps([key, self.digest(inputs), CACHE_SCHEMA], sort_keys=True).encode()).hexdigest()
        stamp = Path(str(output) + '.sha256')
        if output.is_file() and stamp.is_file() and stamp.read_text() == signature:
            self.cached += 1
            return output
        print(label + '...', flush=True)
        # Build beside the old artifact, then replace it only after success.
        temporary = str(output) + '.new'
        self.run([temporary if str(x) == str(output) else x for x in command])
        os.replace(temporary, output)
        stamp.write_text(signature)
        self.digests.pop(output, None)
        self.built += 1
        return output

    def compile(self, source, output, flags=None, asm_flags=None, bits=None, dependencies=()):
        self.compiled[str(output)] = (source, output, flags, asm_flags, bits, dependencies)
        source, output = Path(source), Path(output)
        if in_licenses(source) or in_licenses(output):
            raise ValueError('Cannot compile inside a licenses folder: ' + str(source))
        self.license_inputs.update([source, *dependencies])
        flags = self.flags if flags is None else flags
        if source.suffix == '.asm':
            command = ['nasm', '-f', f'elf{bits or self.target["bits"]}', *(asm_flags or []), str(source), '-o', str(output)]
            inputs = [source, *sorted(source.parent.glob('*.inc'))]
        else:
            # Some host GCC builds inject glibc fortify by default. Freestanding
            # SDOS objects have no libc __*_chk runtime to link against.
            if '-ffreestanding' in flags:
                flags = [*flags, '-U_FORTIFY_SOURCE', '-D_FORTIFY_SOURCE=0']
            if source.suffix in ('.cpp', '.cc', '.cxx'):
                standard = next((f for f in reversed(flags) if f.startswith('-std=c++')), '-std=c++23')
                flags = [f for f in flags if not f.startswith('-std=') and f not in ('-Wstrict-prototypes', '-Wmissing-prototypes')]
                flags += [standard, '-fno-exceptions', '-fno-rtti', '-fno-threadsafe-statics', '-fno-use-cxa-atexit']
            command = [self.cc, *flags, *self.includes, '-c', str(source), '-o', str(output)]
            # C services and drivers also split implementation into .inc files.
            # They must invalidate cached objects just like NASM fragments do.
            inputs = [source, *sorted(source.parent.glob('*.inc'))]
        search = (asm_flags or []) if source.suffix == '.asm' else [*flags, *self.includes]
        inputs += [p for p in self.included_files(source, search) if p not in inputs]
        command, tools = self.with_sdc(command, output, source)
        return self.cached_command(output, [*inputs, *dependencies, *tools], command, f'Compiling [{self.arch}] {source}')

    def sdc_tools(self):
        """SDC toolchain: (re)build the Linux sdcasm/sdcc when their sources changed."""
        folder = ROOT / 'dist/x86_64/sdcutils/linux'
        tools = {'asm': folder / 'sdcasm', 'cc': folder / 'sdcc'}
        sources = [p for p in (ROOT / 'vendor/sdcutils').rglob('*') if p.is_file() and p.suffix in ('.c', '.h', '.py')]
        newest = max(p.stat().st_mtime for p in sources)
        if any(not t.is_file() or t.stat().st_mtime < newest for t in tools.values()):
            print('Building SDC tools (sdcutils_build.sh)...', flush=True)
            subprocess.run(['sh', str(ROOT / 'sdcutils_build.sh')], check=True, cwd=ROOT,
                           env=dict(os.environ, ARCH='x86_64'), stdout=subprocess.DEVNULL)
        self.sdc = tools

    def with_sdc(self, command, output, source):
        """With the SDC toolchain, assembler and C compiles go through sdcasm/sdcc first;
        returns the command and the tool binaries that key its cache entry."""
        if self.toolchain != 'sdc':
            return command, []
        source = Path(source)
        # SDC_EXCLUDE="src/kernel/core/sdfs/*,*.asm": sources that always use gcc/NASM
        excluded = next((p for p in os.environ.get('SDC_EXCLUDE', '').replace(' ', ',').split(',')
                         if p and fnmatch.fnmatch(str(source), p)), None)
        off = self.sdc_off or (f'SDC_EXCLUDE matches {excluded}' if excluded else None)
        if str(source) in self.sdc_kernel_off:
            off = 'the SDC kernel exceeded the BOOT2 load limit; this object (one of the largest) uses gcc'
        if not off and source in self.sdc_fast:
            off = 'SDOS_FAST: speed matters here and SDC does not optimize; this file uses gcc'
        if not off and self.arch == 'x86_64' and '-m32' in command and source.suffix == '.c':
            off = 'the x86_64 BOOT2 holds the USB drivers and has no room for larger code; its C files use gcc'
        fallback = 'clang' if self.arch == 'arm32' else 'gcc'
        off = off and off.replace('uses gcc', 'uses ' + fallback)
        target = [] if self.arch == 'x86_64' else ['--target=' + self.arch]   # after it, -m32/-m64 of a boot stage count
        if off and command[0] in ('nasm', self.cc):
            # built with the fallback tools (size limit, or SDC_EXCLUDE)
            status = Path(str(output) + '.sdc')
            status.parent.mkdir(parents=True, exist_ok=True)
            status.write_text('fallback\t' + off + '\n')
            self.sdc_report.append((status, source))
            return command, []
        if command[0] == 'nasm':
            tool = self.sdc['asm']; sdc = [str(tool), '-q', *target, *command[1:]]
        elif command[0] == self.cc and source.suffix == '.S' and self.arch == 'arm32':
            tool = self.sdc['asm']; sdc = [str(tool), '-q', *target, *command[1:]]
        elif command[0] == self.cc and source.suffix == '.c':
            tool = self.sdc['cc']; sdc = [str(tool), *target, *command[1:]]
        else:
            return command, []
        status = str(output) + '.sdc'
        Path(status).parent.mkdir(parents=True, exist_ok=True)
        self.sdc_report.append((Path(status), source))
        wrapped = ['python3', str(ROOT / 'src/build/sdc_compile.py'), status,
                   '1' if self.sdc_strict else '0', '--', *sdc, '--', *command]
        return wrapped, [tool]

    def write_sdc_report(self):
        if self.toolchain != 'sdc':
            return
        rows, counts = [], {}
        # a unit rebuilt without SDC lists its sources twice: keep the last
        for status, source in dict(self.sdc_report).items():
            text = status.read_text().strip() if status.is_file() else 'unknown'
            kind, _, why = text.partition('\t')
            language = 'asm' if source.suffix in ('.asm', '.S') else 'c'
            counts[(language, kind)] = counts.get((language, kind), 0) + 1
            rows.append(f'{kind:9} {source}' + (f'\n          {why}' if why else ''))
        summary = []
        compilers = {'asm': 'clang', 'c': 'clang'} if self.arch == 'arm32' else {'asm': 'NASM', 'c': 'gcc'}
        for language in ('asm', 'c'):
            done = counts.get((language, 'sdc'), 0)
            total = sum(v for (l, _), v in counts.items() if l == language)
            if total:
                summary.append(f'{language}: {done}/{total} by SDC ({100 * done // total}%), {total - done} fell back to {compilers[language]}')
        report = self.out / 'sdc-report.txt'
        report.write_text('SDC build report\n' + '\n'.join(summary) + '\n\n' + '\n'.join(rows) + '\n')
        print('SDC: ' + '; '.join(summary) + f'\nSDC report: {report}', flush=True)

    def included_files(self, source, flags):
        # All reachable includes (headers, .c/.inc fragments, incbin data) are
        # cache inputs. Conditional includes are over-approximated, never missed.
        search, i = [], 0
        while i < len(flags):
            flag = str(flags[i])
            if flag in ('-I', '-iquote') and i + 1 < len(flags):
                search.append(str(flags[i + 1])); i += 1
            elif flag.startswith('-I') or flag.startswith('-iquote'):
                search.append(flag[2:] if flag.startswith('-I') else flag[7:])
            i += 1
        search = self.include_searches.setdefault(tuple(search), (len(self.include_searches), search))
        key = (Path(source), search[0])
        if key in self.include_results:
            return self.include_results[key]
        found, pending = set(), [Path(source)]
        while pending:
            for candidate, nested in self.include_edges(pending.pop(), search):
                if candidate in found or candidate == Path(source):
                    continue
                found.add(candidate)
                if nested:
                    pending.append(candidate)
        result = sorted(found, key=str)
        self.include_results[key] = result
        return result

    def include_edges(self, path, search):
        # Resolve each file's includes once per include-path set in this run.
        key = (path, search[0])
        if key not in self.include_resolved:
            edges = []
            for c_name, angle_name, directive, asm_name in self.include_scan(path):
                # <...> searches only -I paths (system headers are not inputs);
                # assembler include/incbin paths are also tried from the build root.
                if angle_name:
                    bases = search[1]
                else:
                    bases = [path.parent] + ([] if c_name else ['.']) + search[1]
                for base in bases:
                    candidate = os.path.normpath(os.path.join(str(base), c_name or angle_name or asm_name))
                    parent, name = os.path.split(candidate)
                    if parent not in self.include_dirs:
                        # One directory listing replaces a stat per include path.
                        try: self.include_dirs[parent] = {e.name for e in os.scandir(parent or '.') if e.is_file()}
                        except OSError: self.include_dirs[parent] = set()
                    if name in self.include_dirs[parent]:
                        candidate = Path(candidate)
                        edges.append((candidate, directive.lower() != 'incbin'))
                        break
            self.include_resolved[key] = edges
        return self.include_resolved[key]

    def include_scan(self, path):
        if path not in self.include_scans:
            try:
                text = path.read_text(errors='ignore')
            except OSError:
                text = ''
            self.include_scans[path] = INCLUDE.findall(text)
        return self.include_scans[path]

    def link(self, output, objects, linker, flags=(), libraries=(), ldflags=None):
        output, linker = Path(output), Path(linker)
        if self.arch == 'arm32':
            libraries = [*libraries, self.arm_runtime]
        if any(Path(p).name == 'libgcc.a' for p in libraries):
            self.license_inputs.add(Path('src/build/toolchain/libgcc'))
        dependencies = [*objects, linker, *[Path(p) for p in libraries if not str(p).startswith('-')]]
        command = [self.ld, *(words(self.target['ldflags']) if ldflags is None else ldflags)]
        command += [*flags, '-T', str(linker), '-o', str(output), *map(str, objects), *map(str, libraries)]
        self.cached_command(output, dependencies, command, f'Linking [{self.arch}] {output.name}')
        return output

    def binary(self, elf, output):
        return self.cached_command(output, [elf], [self.objcopy, '-O', 'binary', str(elf), str(output)], 'Creating ' + str(output))

    def copy(self, source, destination):
        source, destination = Path(source), Path(destination)
        destination.parent.mkdir(parents=True, exist_ok=True)
        if destination.is_file() and self.digest([source]) == self.digest([destination]):
            return
        # Compare content, not path-sensitive digest keys.
        if destination.is_file() and self.digests[source] == self.digests[destination]:
            return
        temp = destination.with_name(destination.name + '.new')
        shutil.copyfile(source, temp); os.replace(temp, destination)
        self.digests.pop(destination, None)

    def core_path(self, component):
        common = Path(f'src/kernel/core/{component}/{component}.c')
        return common if common.is_file() else Path(f'src/kernel/arch_specific/x86/{component}.c')

    def kernel_sources(self):
        sources = list(self.schema['common_kernel'])
        if self.target['family'] == 'x86':
            sources += self.schema['x86_kernel']
        return ['src/kernel/' + p for p in sources + self.target['kernel_sources']]

    def symbols_enabled(self, image):
        return rule_mode(self.symbol_rules, image, 'NONE') == 'ON'

    def install_symbols(self, elf, image):
        name = 'SDOS/SYMBOLS/' + image_subpath(image) + '.SDSYM'
        output = self.cache / name
        script = Path('src/build/sdsym.py')
        self.cached_command(output, [elf, script], ['python3', str(script), str(elf), str(output), image, self.arch],
                            f'Symbols [{self.arch}] {image}')
        self.installed[name] = output

    def install_sources(self, image, root):
        mode = rule_mode(self.source_rules, image, 'NONE')
        if mode == 'NONE':
            return
        prefix = 'SDOS/SOURCE/' + image_subpath(image) + '/'
        for path in sorted(Path(root).rglob('*')):
            if not path.is_file() or in_licenses(path) or path.name.endswith(('.sha256', '.new')):
                continue
            suffix = path.suffix.lower()
            if (suffix not in ('.h', '.hpp')) if mode == 'H' else (suffix not in SOURCE_SUFFIXES):
                continue
            self.installed[prefix + path.relative_to(root).as_posix()] = path

    def kernel_flags(self, path, symbols):
        cfg = configuration(path.parent / 'build.conf', self.env)
        if 'arch_specific/x86/' in path.as_posix():
            cfg = configuration(Path('src/kernel/core') / path.stem / 'build.conf', self.env)
        flags = self.flags + (OPT if self.arch == 'i686' and cfg.get('SDOS_OPTIMIZE') == '1' else [])
        return [*flags, *words(cfg.get('SDOS_CFLAGS')), *(['-g'] if symbols else [])]

    def kernel(self):
        objects = []
        kernel_image = '/SDOS/KERNEL.ELF' if self.board == 'rpi1b+' else '/SDOS/KERNEXT.BIN'
        kernel_symbols = self.symbols_enabled(kernel_image)
        for source in ['src/kernel/' + p for p in self.target['kernel_entry']] + self.kernel_sources():
            path = Path(source)
            obj = self.out / 'kernel' / (path.relative_to('src/kernel').as_posix() + '.o')
            objects.append(self.compile(path, obj, self.kernel_flags(path, kernel_symbols)))
        import kernel_modules
        objects.append(kernel_modules.build(self, objects, kernel_symbols))
        linker = 'src/kernel/' + self.target['kernel_linker']
        gc = ['--gc-sections'] if self.target['family'] == 'x86' else []
        try:
            elf = self.link(self.out / 'kernel/kernel.elf', objects, linker, gc)
        except subprocess.CalledProcessError:
            if self.toolchain != 'sdc' or self.sdc_strict:
                raise
            elf = self.kernel_size_fallback(objects, linker, gc)
        self.kernel_finish(elf, kernel_image, kernel_symbols)

    def kernel_size_fallback(self, objects, linker, gc):
        """SDCC code is about twice gcc's size, so the SDC kernel can outgrow
        the BOOT2 load window: rebuild its biggest SDC objects with gcc, one
        at a time, until it links. Other link errors are reported as usual."""
        test = self.out / 'kernel/size-test.elf'
        def overflow():
            command = [self.ld, *words(self.target['ldflags']), *gc, '-T', linker, '-o', str(test), *map(str, objects)]
            result = subprocess.run(command, env=self.env, capture_output=True, text=True)
            return result.returncode != 0 and 'exceeds BOOT2' in result.stderr
        if not overflow():
            raise RuntimeError('Kernel link failed (not a size problem; see the ld errors above)')
        def by_sdc(o):
            status = Path(str(o) + '.sdc')
            return str(o) in self.compiled and status.is_file() and status.read_text().startswith('sdc')
        while overflow():
            candidates = sorted((o for o in objects if by_sdc(o)), key=lambda o: Path(o).stat().st_size, reverse=True)
            if not candidates:
                raise RuntimeError('Kernel exceeds the BOOT2 load limit even with gcc fallbacks')
            arguments = self.compiled[str(candidates[0])]
            print(f'SDC: kernel exceeds the BOOT2 load limit; rebuilding {arguments[0]} with gcc', flush=True)
            self.sdc_kernel_off.add(str(arguments[0]))
            self.compile(*arguments)
        test.unlink(missing_ok=True)
        return self.link(self.out / 'kernel/kernel.elf', objects, linker, gc)

    def kernel_finish(self, elf, kernel_image, kernel_symbols):
        with (self.out / 'symbols.txt').open('w') as stream:
            subprocess.run([self.nm, str(elf)], stdout=stream, env=self.env, check=True)
        if kernel_symbols:
            self.install_symbols(elf, kernel_image)
        self.install_sources(kernel_image, Path('src/kernel'))
        if self.target['kernel_format'] == 'elf':
            if self.board == 'rpi1b+':
                self.installed['SDOS/KERNEL.ELF'] = elf
            else:
                self.boot_outputs['virt/kernel.elf'] = elf
        else:
            image = self.binary(elf, self.cache / 'SDOS/KERNEXT.BIN')
            if image.stat().st_size > self.target['kernel_limit']:
                raise RuntimeError('Kernel exceeds bootloader reservation')
            self.installed['SDOS/KERNEXT.BIN'] = image

    def bootloaders(self):
        if self.board == 'rpi1b+':
            boot = Path('src/bootldr/rpi1')
            out = self.out / 'bootldr/rpi1'
            objects = [self.compile(boot / name, out / (name + '.o'),
                       dependencies=[Path('src/static_files/SDOS/FONTS/TEXT.FNT')] if name == 'font.S' else [])
                       for name in ['start.S', 'parse.c', 'main.c', 'console.c', 'font.S']]
            elf = self.link(out / 'loader.elf', objects, boot / 'loader.ld')
            self.boot_outputs['rpi1/kernel.img'] = self.binary(elf, self.cache / 'bootldr/rpi1/kernel.img')
            wrapper = boot / 'qemu_image.py'
            qemu_image = self.cache / 'bootldr/rpi1/kernel.uimg'
            binary = self.boot_outputs['rpi1/kernel.img']
            self.cached_command(qemu_image, [binary, wrapper],
                ['python3', str(wrapper), str(binary), str(qemu_image)], 'Creating Pi QEMU boot wrapper')
            self.boot_outputs['rpi1/kernel.uimg'] = qemu_image
            self.boot_outputs['rpi1/config.txt'] = boot / 'config.txt'
            import importlib.util
            spec = importlib.util.spec_from_file_location('pi_firmware', 'vendor/rpi-firmware/build/firmware.py')
            firmware = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(firmware)
            for path in firmware.prepare(self.env):
                self.boot_outputs['rpi1/' + path.name] = path
            return
        if self.target['family'] != 'x86':
            return
        boot = Path('src/bootldr/mbr/boot2'); out = self.out / 'bootldr/mbr'
        video = [int(os.environ.get(k, d)) for k, d in [('BOOT_VIDEO', '2'), ('BOOT_VIDEO_WIDTH', '640'), ('BOOT_VIDEO_HEIGHT', '480')]]
        if not (0 <= video[0] <= 2 and 640 <= video[1] <= 1920 and 480 <= video[2] <= 1080):
            raise ValueError('Invalid BOOT_VIDEO settings')
        definitions = ['-I' + str(boot) + '/', *[f'-D{k}={v}' for k, v in zip(['BOOT_VIDEO', 'BOOT_VIDEO_WIDTH', 'BOOT_VIDEO_HEIGHT'], video)]]
        entry = self.compile(boot / 'entry.asm', out / 'entry.o', asm_flags=definitions, bits=32)
        idt = self.compile(boot / 'idt.asm', out / 'idt.o', bits=32)
        # Both x86 kernels share the same small protected-mode MBR loader.
        flags = words(self.schema['targets']['i686']['cflags']) + OPT
        # The retained i686 USB/HID provider shares conventional memory with
        # BOOT2. Only boot-time FAT batches shrink; kernel batches stay 32 KiB.
        flags += ['-DDISK_BATCH_SECTORS=16']
        flags += words('-fno-strict-aliasing -fno-tree-vectorize -fno-delete-null-pointer-checks -fno-unwind-tables -fno-asynchronous-unwind-tables -mno-sse -mno-sse2 -mno-mmx')
        objects = [entry, idt, self.compile(boot / 'main.c', out / 'main.o', flags + (['-DSDOS_BOOT_X64'] if self.arch == 'x86_64' else []))]
        # i686 BOOT2 reads files through BIOS INT 13h and only prepares the
        # kernel, which starts its own ATA/USB drivers from the loaded modules.
        # x86_64 BOOT2 still reads the boot disk with built-in USB/ATA drivers.
        native = self.arch == 'x86_64'
        for component in ['terminal', 'disk', 'ata_disk', 'fat32'] if native else ['terminal', 'disk', 'fat32']:
            extra = OPT if component == 'fat32' and self.arch == 'i686' else []
            objects.append(self.compile(self.core_path(component), out / (component + '.o'), flags + extra))
        for host in ['XHCI', 'EHCI', 'UHCI'] if native else []:
            lower = host.lower(); rename = []
            # Long mode loads a native HID provider after boot.
            hid_flags = ['-DSDOS_BOOT_NO_HID'] if host == 'XHCI' else []
            if host != 'XHCI':
                rename = [f'-D{old}=boot2_{lower}_{new}' for old, new in [('memcpy','memcpy'),('memset','memset'),('usb_host_probe_impl','probe'),('usb_host_init_impl','init'),('usb_host_read_sector_impl','read_sector'),('usb_host_write_sector_impl','write_sector'),('usb_host_get_status_impl','status'),('usb_host_get_name_impl','name'),('usb_host_get_error_stage_impl','error_stage')]]
            objects.append(self.compile(f'src/files/SDOS/DRIVERS/USB/{host}.LIB/{lower}.c', out / (lower + '.o'), flags + OPT + rename + hid_flags))
        # BOOT2 retains only the filesystem/driver entry points it calls or hands
        # to the kernel, not every full-kernel helper in these shared modules.
        elf = self.link(out / 'boot2.elf', objects, boot / 'boot2.ld',
                        ldflags=['-m', 'elf_i386', '--gc-sections'])
        binary = self.binary(elf, self.cache / 'bootldr/mbr/boot2.bin')
        sectors = (binary.stat().st_size + 511) // 512
        if sectors > 127:
            raise RuntimeError(f'BOOT2 too large: {sectors} sectors')
        mbr = self.cache / 'bootldr/mbr/mbr_boot_rec.bin'; source = Path('src/bootldr/mbr/mbr_boot_rec.asm')
        command, tools = self.with_sdc(['nasm', '-f', 'bin', f'-DKERNEL_SECTORS={sectors}', str(source), '-o', str(mbr)], mbr, source)
        self.cached_command(mbr, [source, *tools], command, 'Building MBR')
        if mbr.stat().st_size != 512:
            raise RuntimeError('Invalid MBR size')
        volume = self.cache / 'bootldr/mbr/volume_boot_rec.bin'
        command, tools = self.with_sdc(['nasm', '-f', 'bin', '-DVOLUME', f'-DKERNEL_SECTORS={sectors}', str(source), '-o', str(volume)], volume, source)
        self.cached_command(volume, [source, *tools], command, 'Building the boot sector of the system volume')
        cdrom = self.cache / 'bootldr/mbr/cd_boot_rec.bin'
        command, tools = self.with_sdc(['nasm', '-f', 'bin', '-DCDROM', f'-DKERNEL_SECTORS={sectors}', str(source), '-o', str(cdrom)], cdrom, source)
        self.cached_command(cdrom, [source, *tools], command, 'Building the boot sector of a CD')
        self.boot_outputs.update({'mbr/boot2.bin': binary, 'mbr/mbr_boot_rec.bin': mbr, 'mbr/cd_boot_rec.bin': cdrom})
        # POWER SEMIREBOOT starts these copies, so the loader can be updated as files.
        self.installed.update({'SDOS/BOOT/BOOT2.BIN': binary, 'SDOS/BOOT/MBR.BIN': mbr, 'SDOS/BOOTLDR.BIN': volume})
        if 'efi' in self.target['bootloaders']:
            source = Path('src/bootldr/efi/i686/boot.c')
            # PE firmware rejects ELF-only sections with RVAs outside the image.
            obj = self.compile(source, self.out / 'bootldr/efi/boot.o', flags + OPT + words(self.target['efi_cflags']))
            efi = self.cache / 'bootldr/efi/boot.efi'
            cmd = ['ld', '-mi386pe', '--subsystem', '10', '--entry', 'efi_main', '--image-base', '0x05000000', '--file-alignment', '0x200', '--section-alignment', '0x1000', '--stack', '0x20000', '-o', str(efi), str(obj), str(idt)]
            self.cached_command(efi, [obj, idt], cmd, 'Linking IA32 EFI loader')
            self.boot_outputs['efi/boot.efi'] = efi
        self.efi64()

    def efi64(self):
        """The loader for computers with a 64-bit UEFI. It starts both systems."""
        boot = Path('src/bootldr/efi/x86_64'); out = self.out / 'bootldr/efi64'
        flags = words('-m64 -Os -ffreestanding -fpie -fno-stack-protector -fno-builtin -fno-strict-aliasing -fno-jump-tables '
                      '-fno-tree-vectorize -fno-tree-loop-distribute-patterns -fno-unwind-tables -fno-asynchronous-unwind-tables '
                      '-fcf-protection=none -mno-red-zone -mno-sse -mno-sse2 -mno-mmx -mcmodel=small -fvisibility=hidden -Wall -Wextra')
        flags += ['-DSDOS_BOOT_X64'] if self.arch == 'x86_64' else []
        objects = [self.compile(boot / 'start.asm', out / 'start.o', bits=64), self.compile(boot / 'boot.c', out / 'boot.o', flags)]
        elf = self.link(out / 'boot.elf', objects, boot / 'boot.ld', ldflags=['-m', 'elf_x86_64', '--emit-relocs', '--build-id=none'])
        efi = self.cache / 'bootldr/efi/bootx64.efi'; tool = Path('src/build/make_efi.py')
        self.cached_command(efi, [elf, tool], ['python3', str(tool), str(elf), str(efi)], 'Creating the 64-bit EFI loader')
        self.boot_outputs['efi/bootx64.efi'] = efi
        # In every image: a stick made for the BIOS starts on a UEFI as well.
        self.installed['EFI/BOOT/BOOTX64.EFI'] = efi
        if 'efi/boot.efi' in self.boot_outputs:
            self.installed['EFI/BOOT/BOOTIA32.EFI'] = self.boot_outputs['efi/boot.efi']

    def arm_entry(self, unit, cfg, work):
        exports = [item.split('=', 1) for item in words(cfg.get('SDOS_ARM_EXPORTS'))]
        names = [item[0] for item in exports]
        if unit.suffix == '.LIB' and not names:
            raise ValueError(f'{unit}: ARM library needs SDOS_ARM_EXPORTS')
        entry = '.syntax unified\n.arm\n.section .text.entry,"ax"\n.global _start\n_start:\n'
        if names:
            entry += f'.ascii "KLIB"\n.hword 2, {len(names)}\n'
            for i, name in enumerate(names):
                if len(name) > 23 or not name.replace('_', '').isalnum():
                    raise ValueError('Invalid export: ' + name)
                entry += f'.word 0, stub{i} - _start\n.asciz "{name}"\n.zero {23-len(name)}\n'
            entry += ''.join(f'stub{i}: b {item[-1]}\n' for i, item in enumerate(exports))
        else:
            entry += 'b app_main\n'
        path = work / 'entry.S'; path.parent.mkdir(parents=True, exist_ok=True)
        if not path.exists() or path.read_text() != entry:
            path.write_text(entry)
        return path

    def unit(self, unit, cfg):
        self.license_inputs.add(unit)
        relative = unit.relative_to(INSTALLER if unit.is_relative_to(INSTALLER) else PROGRAMS).as_posix()
        mode = cfg.get('SDOS_MODE') or ('app' if unit.suffix == '.BIN' else 'library')
        # SDOS and the medium of the installer can have different programs of the same name.
        own = 'installer' if unit.is_relative_to(INSTALLER) else ''
        work = self.out / 'units' / own / relative
        output = self.cache / own / relative
        print(f'Package [{self.arch}] {relative}', flush=True)
        image = '/' + relative
        symbols = self.symbols_enabled(image)
        flags = self.flags + words(cfg.get('SDOS_CFLAGS')) + (['-g'] if symbols else [])
        if self.arch == 'i686':
            if mode == 'library': flags += OPT
            if cfg.get('SDOS_NO_SIMD') == '1': flags += NO_SIMD
        elif self.arch == 'arm32':
            flags += ['-fpie', '-mno-movt']
        vendor_flags, libraries = self.vendor(cfg.get('SDOS_VENDOR') or '')
        flags += vendor_flags
        if mode == 'vendor':
            # The vendor recipe links the whole program itself.
            if len(libraries) != 1:
                raise ValueError(relative + ': SDOS_MODE=vendor needs a recipe that returns one finished program')
            self.license_inputs.add(Path('vendor') / cfg['SDOS_VENDOR'])
            self.copy(libraries[0], output)
            self.installed[relative] = output
            self.install_sources(image, unit)
            self.generate_unit_files(unit, cfg)
            return
        if cfg.get('SDOS_USB_HOST_NAME'):
            flags += ['-DUSB_HOST_PROGIF=' + cfg['SDOS_USB_HOST_PROGIF'], '-DUSB_HOST_NAME="' + cfg['SDOS_USB_HOST_NAME'] + '"']
        exclude = words(cfg.get('SDOS_EXCLUDE_SOURCES'))
        for name in words(cfg.get('SDOS_FAST')):
            if not (unit / name).is_file():
                raise ValueError(f'{relative}: SDOS_FAST names {name}, which does not exist')
            self.sdc_fast.add(unit / name)
        sources = [s for s in sorted(unit.rglob('*')) if not in_licenses(s) and s.suffix in ('.c', '.cpp', '.cc', '.cxx', '.asm', '.S') and s.relative_to(unit).as_posix() not in exclude]
        # Only the selected target/family may contribute architecture-specific files.
        sources = [s for s in sources if 'arch_specific' not in s.parts or s.parts[s.parts.index('arch_specific')+1] in (self.arch, self.target['family'])]
        if self.arch == 'arm32':
            # NASM wrappers are replaced by the ARM export table, never linked
            # into an ARM executable. Implementation sources remain shared.
            sources = [s for s in sources if s.suffix != '.asm']
            sources.insert(0, self.arm_entry(unit, cfg, work))
            sources.append(Path('src/runtime/arm32/memory.c'))
            sources.append(Path('src/runtime/arm32/context.S'))
        elif mode == 'app':
            entry = Path(self.target['app_entry'])
            # i686 flat apps have no header: a tagged entry stub marks ring 3.
            if self.arch == 'i686' and ring_settings(cfg, unit)[0]:
                entry = Path('src/runtime/bin_entry_ring3.asm')
            elif self.arch == 'i686' and love_bsods(cfg, unit):
                entry = Path('src/runtime/bin_entry_bsod.asm')
            sources.insert(0, entry)
        first = cfg.get('SDOS_FIRST_OBJECT')
        # Both x86 ELF and flat loaders expect the export table before code.
        # ARM generates its own table; SDOS_HEADER replaces a native wrapper.
        if first and self.arch != 'arm32' and not cfg.get('SDOS_HEADER'):
            first = unit / first; sources.remove(first); sources.insert(0, first)
        if cfg.get('SDOS_HEADER') and self.arch != 'arm32':
            sources.insert(0, Path('src') / cfg['SDOS_HEADER'])
        if not sources:
            raise ValueError('No sources in ' + str(unit))
        flat = self.arch == 'i686' and (mode == 'flat' or (not cfg and all(s.suffix == '.asm' for s in sources)))
        if flat and cfg.get('SDOS_POSTLINK'):
            raise ValueError('SDOS_POSTLINK requires an ELF module: ' + relative)
        asm_flags = words(cfg.get('SDOS_NASM_FLAGS'))
        if self.arch == 'x86_64': asm_flags += ['-DSDOS_BITS=64']
        if flat:
            self.license_inputs.update(sources)
            if len(sources) != 1: raise ValueError('Flat library must have one assembly source')
            command, tools = self.with_sdc(['nasm', '-f', 'bin', *asm_flags, str(sources[0]), '-o', str(output)], work / 'flat.bin', sources[0])
            self.cached_command(output, [*sources, *tools], command, 'Assembling ' + relative)
        else:
            extra_inputs = [Path('src') / p for p in words(cfg.get('SDOS_EXTRA_INPUTS'))]
            if symbols and self.arch != 'arm32': asm_flags = [*asm_flags, '-g', '-F', 'dwarf']
            objects = [self.compile(s, work / f'{i}-{s.stem}.o', flags + (words(cfg.get('SDOS_CXXFLAGS')) if s.suffix in ('.cpp', '.cc', '.cxx') else []), asm_flags, dependencies=extra_inputs) for i, s in enumerate(sources)]
            for core in words(cfg.get('SDOS_EXTRA_CORE')):
                coreflags = list(self.flags)
                if self.arch == 'i686':
                    ccfg = configuration(Path(f'src/kernel/core/{core}/build.conf'), self.env)
                    coreflags += OPT if ccfg.get('SDOS_OPTIMIZE') == '1' else []
                objects.append(self.compile(self.core_path(core), work / ('core-' + core + '.o'), coreflags))
            linker = self.target['module_linker'] or str(unit / (cfg.get('SDOS_LINKER') or ('user_bin.ld' if mode == 'app' else 'library.ld')))
            # i686 apps are ELF linked at 0 with relocations: the kernel loads
            # each one into its own heap allocation (no fixed app slot).
            fmt = (cfg.get('SDOS_OUTPUT_FORMAT') or ('elf' if (unit.suffix == '.LIB' and not cfg) or mode == 'app' else 'binary')) if self.arch == 'i686' else 'elf'
            linkflags = words(cfg.get('SDOS_LDFLAGS'))
            if fmt == 'elf': linkflags += ['--emit-relocs']
            if mode == 'library' or self.arch == 'x86_64': linkflags += ['--gc-sections']
            if self.arch == 'x86_64': libraries += [subprocess.check_output(['gcc', '-m64', '-print-libgcc-file-name'], text=True).strip()]
            elf = self.link(work / 'output.elf', objects, linker, linkflags, libraries)
            if cfg.get('SDOS_POSTLINK'):
                if fmt != 'elf':
                    raise ValueError('SDOS_POSTLINK requires ELF output: ' + relative)
                hook = Path('src') / cfg['SDOS_POSTLINK']
                if not hook.resolve().is_relative_to(ROOT.resolve()):
                    raise ValueError('Post-link hook escapes repository: ' + str(hook))
                inputs = [elf, hook, *[Path('src') / p for p in words(cfg.get('SDOS_POSTLINK_INPUTS'))]]
                processed = work / 'postlinked.elf'
                # Preserve the raw link cache; publish only a successful hook's output.
                elf = self.cached_command(processed, inputs,
                    ['python3', str(hook), str(elf), str(processed)], 'Post-linking ' + relative)
            if symbols:
                self.install_symbols(elf, image)
                if fmt == 'elf':
                    # The image keeps loadable sections and relocations only.
                    elf = self.cached_command(work / 'stripped.elf', [elf],
                        [self.objcopy, '--strip-debug', str(elf), str(work / 'stripped.elf')], 'Stripping ' + relative)
            if fmt == 'elf': self.copy(elf, output)
            else: self.binary(elf, output)
            ring3, importable = ring_settings(cfg, unit)
            bsod = love_bsods(cfg, unit)
            if (ring3 or importable or bsod) and self.target['family'] == 'x86':
                data = output.read_bytes()
                stamped = stamp_ring(data, unit, ring3, importable, bsod)
                if stamped != data:
                    output.write_bytes(stamped)
                    self.digests.pop(output, None)
        limit = int(cfg.get('SDOS_MAX_SIZE') or '0')
        if limit and output.stat().st_size > limit:
            if self.toolchain == 'sdc' and not self.sdc_off and not self.sdc_strict:
                # SDCC code is larger than gcc -O2: rebuild this unit with the
                # fallback compilers so it fits, and say so in the report.
                print(f'SDC: {relative} is {output.stat().st_size} bytes (limit {limit}); rebuilding it with gcc/NASM', flush=True)
                self.sdc_off = f'{relative} with SDC code was {output.stat().st_size} bytes, over its {limit} byte limit'
                try:
                    return self.unit(unit, cfg)
                finally:
                    self.sdc_off = None
            raise RuntimeError(f'{relative}: {output.stat().st_size} bytes exceeds {limit}')
        self.installed[relative] = output
        self.install_sources(image, unit)
        for alias in words(cfg.get('SDOS_OUTPUT_ALIASES')):
            self.copy(output, self.cache / alias); self.installed[alias] = self.cache / alias
        self.generate_unit_files(unit, cfg)

    def generate_unit_files(self, unit, cfg):
        if not cfg.get('SDOS_GENERATOR'):
            return
        from unit_generators import generate_units
        generated, artifacts = generate_units([(unit, cfg)],
            Path(self.env.get('SDOS_PROJECT_ROOT', ROOT)) / '.factory-cache'
            / self.cache.relative_to(cache_root()), self.env)
        for incoming, registered in ((generated, self.installed), (artifacts, self.artifact_outputs)):
            if {p.casefold() for p in incoming} & {p.casefold() for p in registered}:
                raise ValueError('Generated files conflict with registered unit outputs')
        self.installed.update(generated)
        self.artifact_outputs.update(artifacts)

    def install_artifacts(self):
        root = self.dist / 'artifacts'
        for name, source in getattr(self, 'artifact_outputs', {}).items():
            destination = root / name
            if not destination.resolve().is_relative_to(root.resolve()):
                raise ValueError('Invalid artifact path: ' + name)
            self.copy(source, destination)
            shutil.copymode(source, destination)

    def vendor(self, name):
        from vendors import prepare
        if name not in self.vendor_results:
            self.vendor_results[name] = prepare(self, name)
        flags, objects = self.vendor_results[name]
        return list(flags), list(objects)

    def generated_files(self):
        if self.target['family'] == 'x86':
            hiber = self.cache / 'SDOS/HIBER.BIN'
            if not hiber.exists() or hiber.stat().st_size != 9437184:
                hiber.parent.mkdir(parents=True, exist_ok=True)
                with hiber.open('wb') as f: f.truncate(9437184)
            self.installed['SDOS/HIBER.BIN'] = hiber
        self.run(['sh', '-c', '. src/runtime/ca_store.sh; generate_ca_store'])
        for p in sorted(Path('build/vendor/ca').glob('*')):
            if p.suffix == '.DER' or p.name == 'BUNDLE.BIN':
                self.installed['SDOS/CONFIG/CA/TLS/' + p.name] = p

    def install(self):
        tree = {p.relative_to('src/static_files').as_posix(): p for p in Path('src/static_files').rglob('*') if p.is_file() and not in_licenses(p) and p.name != 'vendorcfg.json'}
        tree.update(self.installed)
        self.license_inputs.update(tree.values())
        self.license_inputs.update(self.boot_outputs.values())
        self.install_licenses()
        self.stage(tree, self.dist / 'filesystem', self.out / 'filesystem-manifest.json')
        if self.installer_units:
            self.stage(self.installer_files, self.dist / 'installer', self.out / 'installer-manifest.json')
        for name, source in self.boot_outputs.items(): self.copy(source, self.dist / 'bootldr' / name)
        self.finish_filesystem()
        self.install_artifacts()

    def stage(self, tree, filesystem, manifest):
        old = json.loads(manifest.read_text()) if manifest.exists() else []
        # Prune only previously managed files; never delete user-added media.
        for name in set(old) - set(tree):
            if managed_license(name): continue  # The license manifest owns migration/pruning.
            path = filesystem / name
            if path.resolve().is_relative_to(filesystem.resolve()) and path.is_file(): path.unlink()
        for i, (name, source) in enumerate(sorted(tree.items()), 1):
            destination = filesystem / name
            if not destination.resolve().is_relative_to(filesystem.resolve()): raise ValueError('Invalid installed path: ' + name)
            self.copy(source, destination)
            if i % 25 == 0 or i == len(tree): print(f'Filesystem [{self.arch}] {i}/{len(tree)} files', flush=True)
        manifest.write_text(json.dumps(sorted(tree), indent=2) + '\n')

    def build_expansion(self):
        """Only the units and static files of the selected expansions, each in a folder of its own."""
        names = expansion_names(os.environ.get('EXPANSIONS', ''))
        if not names:
            raise ValueError('--expansion-only needs EXPANSIONS')
        for name in names:
            source = Path(self.env.get('SDOS_PROJECT_ROOT', ROOT)) / 'src_expansions' / name
            units = [(unit, cfg) for unit, cfg in self.units if (source / 'files' / unit.relative_to('src/files')).is_dir()]
            if not units and (source / 'files').is_dir():
                raise ValueError(f'The expansion {name} has no program for {self.arch} (try ARCH=x86_64)')
            self.installed = {}; self.license_inputs.clear()
            for unit, cfg in units: self.unit(unit, cfg)
            static = Path('src/static_files')
            tree = {p.relative_to(source / 'static_files').as_posix(): static / p.relative_to(source / 'static_files')
                    for p in (source / 'static_files').rglob('*') if p.is_file() and not in_licenses(p) and p.name != 'vendorcfg.json'}
            tree.update(self.installed)
            self.license_inputs.update(tree.values())
            out, filesystem = self.out / 'expansions' / name, self.dist / 'expansions' / name / 'filesystem'
            sync_licenses(ROOT, filesystem, out, {'other': sorted(map(str, self.license_inputs))}, self.arch, self.board, self.use_licenses)
            self.stage(tree, filesystem, out / 'filesystem-manifest.json')
            print(f'Expansion complete: {name} [{self.arch}], {self.built} rebuilt steps, {self.cached} cached steps.\nFilesystem: {filesystem}', flush=True)

    def finish_filesystem(self):
        deletions = read_deletions([Path('src')])
        apply_deletions(self.dist / 'filesystem', deletions)
        (self.dist / 'build-selection.json').write_text(json.dumps({
            'expansions': expansion_names(os.environ.get('EXPANSIONS', '')),
            'deletions': deletions,
        }, indent=2) + '\n')

    def install_licenses(self, kernel_only=False):
        groups = {'kernel': sorted(map(str, self.kernel_license_inputs)),
                  'other': sorted(map(str, self.license_inputs))}
        if kernel_only:
            state = self.out / 'license-inputs.json'
            if state.exists():
                groups['other'] = json.loads(state.read_text())['groups']['other']
            elif (self.out / 'filesystem-manifest.json').exists():
                if self.use_licenses:
                    raise ValueError('Run one full build to establish license dependencies before --kernel-only')
                sync_licenses(ROOT, self.dist / 'filesystem', self.out, groups,
                              self.arch, self.board, False, save_inputs=False)
                return
        sync_licenses(ROOT, self.dist / 'filesystem', self.out, groups,
                      self.arch, self.board, self.use_licenses)

    def build(self, kernel_only=False):
        if kernel_only and (self.dist / 'build-selection.json').is_file():
            previous = json.loads((self.dist / 'build-selection.json').read_text())['expansions']
            if previous != expansion_names(os.environ.get('EXPANSIONS', '')):
                raise ValueError('Switching EXPANSIONS requires a full build, not --kernel-only')
        self.kernel()
        self.kernel_license_inputs = set(self.license_inputs)
        self.license_inputs.clear()
        if kernel_only:
            self.install_licenses(kernel_only=True)
            for name, source in self.installed.items(): self.copy(source, self.dist / 'filesystem' / name)
            for name, source in self.boot_outputs.items(): self.copy(source, self.dist / 'bootldr' / name)
            self.finish_filesystem()
            self.write_sdc_report()
            print(f'Kernel complete: {self.arch}, {self.built} rebuilt steps, {self.cached} cached steps.', flush=True)
            return
        self.bootloaders()
        for unit, cfg in self.units: self.unit(unit, cfg)
        system, self.installed = self.installed, {}
        for unit, cfg in self.installer_units: self.unit(unit, cfg)
        self.installer_files, self.installed = self.installed, system
        self.generated_files()
        self.install()
        self.write_sdc_report()
        print(f'Build complete: {self.arch}, {self.built} rebuilt steps, {self.cached} cached steps.\nFilesystem: {self.dist}/filesystem\nBootloaders: {self.dist}/bootldr', flush=True)

def main():
    os.chdir(ROOT)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--arch', choices=['i686','x86_64','arm32'], default=os.environ.get('ARCH','i686'))
    parser.add_argument('--board', help='ARM board: virt (default) or rpi1b+')
    parser.add_argument('--plan', action='store_true', help='Print the selected source graph without compiling')
    parser.add_argument('--kernel-only', action='store_true', help='Build/install just the shared kernel, preserving existing packages')
    parser.add_argument('--expansion-only', action='store_true', help='Build just the programs and files of the expansions in EXPANSIONS')
    args = parser.parse_args()
    if args.arch not in ('i686','x86_64','arm32'): parser.error('Unsupported ARCH')
    builder = Builder(args.arch, args.plan, args.board)
    if args.plan:
        print(json.dumps({'arch': args.arch, 'board': builder.board, 'output': str(builder.dist), 'expansions': expansion_names(os.environ.get('EXPANSIONS', '')), 'cflags': builder.flags, 'kernel': builder.kernel_sources(), 'packages': [str(p) for p, _ in builder.units], 'installer': [str(p) for p, _ in builder.installer_units], 'filesystem_source': 'src/files', 'static_source': 'src/static_files', 'bootloaders': builder.target['bootloaders']}, indent=2))
    elif args.expansion_only:
        builder.build_expansion()
    else:
        builder.build(args.kernel_only)

if __name__ == '__main__':
    try: main()
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as error:
        print('Build failed: ' + str(error), file=sys.stderr); sys.exit(1)
