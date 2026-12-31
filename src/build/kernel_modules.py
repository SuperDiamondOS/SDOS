"""Kernel modules: parts of the kernel built as /SDOS/MODULES/<NAME>.LIB.

The C sources do not know about it. Each side gets a generated assembly file:
one small jump per function that lives on the other side, going through a table
that kernel_module_load() (src/kernel/core/modules) fills in. Only functions
can cross; sharing a variable is a build error."""
import hashlib
import importlib.util
from pathlib import Path
import subprocess

FUNCTION_TYPES = 'TtWi'


def symbols(builder, objects):
    """Returns {defined name: nm type}, {strong undefined}, {weak undefined}."""
    text = subprocess.run([builder.nm, '-g', *map(str, objects)], check=True, text=True,
                          stdout=subprocess.PIPE, env=builder.env).stdout
    defined, strong, weak = {}, set(), set()
    for line in text.splitlines():
        parts = line.split()
        if len(parts) == 2 and parts[0] in ('U', 'w', 'v'):
            (strong if parts[0] == 'U' else weak).add(parts[1])
        elif len(parts) == 3:
            defined[parts[2]] = parts[1]
    return defined, strong - set(defined), weak - set(defined) - strong


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.is_file() or path.read_text() != text:
        path.write_text(text)
    return path


def x86(builder):
    wide = builder.arch == 'x86_64'
    return ('dq', 8, 'rel ', 'mov rax, {}') if wide else ('dd', 4, '', 'mov eax, {}')


def kernel_glue(builder, modules):
    """modules: [(name, imports, {export: missing value}, abi)]"""
    if builder.arch == 'arm32':
        out = ['.syntax unified', '.arm', '.text']
        for name, imports, exports, abi in modules:
            for i, export in enumerate(exports):
                out += [f'.global {export}', f'.type {export}, %function', f'{export}:',
                        '  ldr ip, 1f', '  ldr pc, [ip]', f'1: .word {name}_exports + {4 * i}']
        for value in sorted({v for m in modules for v in m[2].values()}):
            out += [f'missing_{abs(value)}{"n" if value < 0 else ""}:', f'  ldr r0, =({value})', '  bx lr']
        out += ['.ltorg', '.data', '.balign 4']
        for name, imports, exports, abi in modules:
            out += [f'{name}_exports:', *(f'  .word missing_{abs(v)}{"n" if v < 0 else ""}' for v in exports.values()), '  .word 0',
                    f'{name}_imports:', *(f'  .word {i}' for i in imports), '  .word 0',
                    f'{name}_name: .asciz "{name}"', '.balign 4']
        out += ['.global kernel_module_table', 'kernel_module_table:']
        for name, imports, exports, abi in modules:
            out += [f'  .word {name}_name, {name}_imports, {name}_exports, {len(imports)}, {len(exports)}, {abi}, 0']
        out += ['.global kernel_module_count', f'kernel_module_count: .word {len(modules)}']
        return '\n'.join(out) + '\n'
    word, size, rel, result = x86(builder)
    label = lambda v: f'missing_{abs(v)}' + ('n' if v < 0 else '')
    out = ['section .text']
    here = {e for m in modules for e in m[2]}   # one module calling another goes through the jump below
    for name, imports, exports, abi in modules:
        out += [f'extern {i}' for i in imports if i not in here]
        for i, export in enumerate(exports):
            out += [f'global {export}', f'{export}: jmp [{rel}{name}_exports+{size * i}]']
    for value in sorted({v for m in modules for v in m[2].values()}):
        out += [f'{label(value)}:', '  ' + result.format(value), '  ret']
    out += ['section .data', f'align {size}']
    for name, imports, exports, abi in modules:
        out += [f'{name}_exports:', *(f'  {word} {label(v)}' for v in exports.values()), f'  {word} 0',
                f'{name}_imports:', *(f'  {word} {i}' for i in imports), f'  {word} 0',
                f"{name}_name: db '{name}',0", f'align {size}, db 0']
    out += ['global kernel_module_table', 'kernel_module_table:']
    for name, imports, exports, abi in modules:
        out += [f'  {word} {name}_name', f'  {word} {name}_imports', f'  {word} {name}_exports',
                f'  dd {len(imports)}, {len(exports)}, {abi}, 0']
    out += ['global kernel_module_count', f'kernel_module_count: dd {len(modules)}',
            'section .note.GNU-stack noalloc noexec nowrite progbits']
    return '\n'.join(out) + '\n'


def module_glue(builder, imports, exports, abi):
    """KLIB header (one export, kernel_module) plus jumps to the kernel."""
    if builder.arch == 'arm32':
        out = ['.syntax unified', '.arm', '.section .text.entry,"ax"', '.global _start', '_start:',
               '.ascii "KLIB"', '.hword 2, 1', '.word 0, entry - _start', '.asciz "kernel_module"', '.zero 10',
               'entry:', '  ldr r0, 1f', '  bx lr', '1: .word header']
        for i, name in enumerate(imports):
            out += [f'.global {name}', f'.type {name}, %function', f'{name}:',
                    '  ldr ip, 1f', '  ldr pc, [ip]', f'1: .word imports + {4 * i}']
        out += ['.data', '.balign 4', f'header: .word 0x444f4d4b, {abi}, {len(imports)}, {len(exports)}, imports, exports',
                f'imports: .zero {4 * len(imports) + 4}', 'exports:', *(f'  .word {e}' for e in exports)]
        return '\n'.join(out) + '\n'
    word, size, rel, _ = x86(builder)
    out = ['section .text', 'global _start', *(f'extern {e}' for e in exports), '_start:',
           "db 'KLIB'", 'dw 2,1', 'dw 1,0', 'dd entry-_start', "db 'kernel_module',0", 'times 24-14 db 0',
           'entry:', '  lea rax, [rel header]' if size == 8 else '  mov eax, header', '  ret']
    for i, name in enumerate(imports):
        out += [f'global {name}', f'{name}: jmp [{rel}imports+{size * i}]']
    out += ['section .data', f'align {size}', f'header: dd 0x444f4d4b, {abi}, {len(imports)}, {len(exports)}',
            f'  {word} imports, exports', f'imports: times {len(imports) + 1} {word} 0',
            'exports:', *(f'  {word} {e}' for e in exports),
            'section .note.GNU-stack noalloc noexec nowrite progbits']
    return '\n'.join(out) + '\n'


def bearssl(builder):
    """The small primitive subset of encrypted SDFS, not the TLS library."""
    spec = importlib.util.spec_from_file_location('sdfs_crypto_recipe', 'vendor/bearssl/build/sdfs.py')
    recipe = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(recipe)
    return recipe.kernel_objects(builder)


def build(builder, kernel_objects, debug):
    """Builds every module; returns the kernel's glue object."""
    arm = builder.arch == 'arm32'
    extension = '.S' if arm else '.asm'
    base_flags = builder.flags
    parts = {}
    try:
        if arm:
            builder.flags = [*base_flags, '-fpie', '-mno-movt']
        for name, spec in builder.schema['kernel_modules'].items():
            if builder.arch not in spec.get('archs', [builder.arch]):
                continue
            sources = [Path('src/kernel') / s for s in spec['sources']]
            objects = [builder.compile(s, builder.out / 'kmod' / name / (s.stem + '.o'), builder.kernel_flags(s, debug)) for s in sources]
            headers = {h for s in sources for h in builder.included_files(s, builder.includes) if h.suffix == '.h'}
            if spec.get('bearssl'):
                objects += bearssl(builder)
            parts[name] = (spec, objects, symbols(builder, objects), headers)
    finally:
        builder.flags = base_flags
    kernel_defined, kernel_strong, kernel_weak = symbols(builder, kernel_objects)
    wanted = {name: kernel_strong | kernel_weak for name in parts}
    for name in parts:
        for other, (_, _, (_, strong, weak), _) in parts.items():
            if other != name:
                wanted[name] = wanted[name] | strong | weak
    exports = {}
    for name, (spec, _, (defined, _, _), _) in parts.items():
        missing = spec.get('missing', {})
        exports[name] = {e: missing.get(e, 0) for e in sorted(set(defined) & wanted[name] - set(kernel_defined))}
        for e in [*missing, *exports[name]]:
            if e not in exports[name] or defined[e] not in FUNCTION_TYPES:
                raise RuntimeError(f'Kernel module {name}: {e} is not a function the kernel uses')
    available = {**kernel_defined, **{e: 'T' for m in exports.values() for e in m}}
    table = []
    for name, (spec, objects, (_, strong, weak), headers) in parts.items():
        imports = sorted((strong | weak) & set(available))
        for i in imports:
            if available[i] not in FUNCTION_TYPES:
                raise RuntimeError(f'Kernel module {name} uses the kernel variable {i}; only functions can be shared')
        # Internal structures cross the boundary: any header change makes the
        # pair incompatible, and the loader refuses it instead of crashing.
        identity = '\n'.join([builder.arch, *imports, '', *exports[name], builder.digest(sorted(headers, key=str))])
        abi = int(hashlib.sha256(identity.encode()).hexdigest()[:8], 16)
        work = builder.out / 'kmod' / name
        glue = builder.compile(write(work / ('glue' + extension), module_glue(builder, imports, exports[name], abi)), work / 'glue.o')
        flags = ['--emit-relocs', '--gc-sections', *(f'--defsym={w}=0' for w in sorted(weak - set(available)))]
        linker = builder.target['module_linker'] or 'src/kernel/core/modules/module.ld'
        elf = builder.link(work / 'output.elf', [glue, *objects], linker, flags)
        relative = f'SDOS/MODULES/{name}.LIB'
        if debug:
            builder.install_symbols(elf, '/' + relative)
            elf = builder.cached_command(work / 'stripped.elf', [elf],
                [builder.objcopy, '--strip-debug', str(elf), str(work / 'stripped.elf')], 'Stripping ' + relative)
        builder.copy(elf, builder.cache / relative)
        builder.installed[relative] = builder.cache / relative
        table.append((name, imports, exports[name], abi))
    path = write(builder.out / 'kmod' / ('kernel_glue' + extension), kernel_glue(builder, table))
    return builder.compile(path, builder.out / 'kmod/kernel_glue.o')
