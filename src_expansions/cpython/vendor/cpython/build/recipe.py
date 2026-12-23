"""CPython for SDOS (x86_64), built on vendor/musl; used by src_expansions/cpython.

The unit gets PYTHON3.BIN. The library goes to /SDOS/PROGRAMS/CPYTHON/lib.
"""
import importlib.util
import shutil
from pathlib import Path

ROOT = Path('vendor/cpython')
SDOS = ROOT / 'build/sdos'
PLACE = 'SDOS/PROGRAMS/CPYTHON/lib/'


def musl():
    spec = importlib.util.spec_from_file_location('sdos_musl', 'vendor/musl/build/recipe.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def prepare(b):
    library = musl()
    sysroot = library.sysroot(b)
    work = Path('build/vendor/cpython/x86_64')
    built, program, modules = work / 'cpython.tar', work / 'PYTHON3.BIN', work / 'python313.zip'
    lib = library.files(ROOT / 'Lib')
    used = [*library.files(Path('vendor/zlib'), skip=('licenses',)), *library.files(Path('vendor/bearssl/inc')), *library.files(Path('vendor/bearssl/src'))]
    api = [Path('src/files/SDOS/LIBS/USB/SERIAL.LIB/serial.h'), *sorted(Path('src/files/SDOS/LIBS/KERNEL.LIB').glob('*.h'))]
    b.cached_command(built, [*library.files(ROOT, skip=('licenses', 'build')), SDOS / 'build.sh', SDOS / '_sdosmodule.c', SDOS / '_sdtls.c', *used, *api, *library.tools(), sysroot],
                     ['sh', str(SDOS / 'build.sh'), str(sysroot), str(built)], 'Building vendor cpython')
    host = shutil.which('python3.13') or 'python3'
    b.cached_command(modules, [built, SDOS / 'pack.py', *lib, *library.files(SDOS / 'Lib')],
                     [host, '-I', str(SDOS / 'pack.py'), str(built), str(modules)], 'Packing the CPython library')
    b.cached_command(program, [built], ['sh', '-c', 'tar -xOf "$1" ./PYTHON3.BIN > "$2"', 'sh', str(built), str(program)], 'Unpacking PYTHON3.BIN')
    # os.py and lib-dynload are how the interpreter recognises its library folder.
    b.installed[PLACE + 'python313.zip'] = modules
    b.installed[PLACE + 'python3.13/os.py'] = ROOT / 'Lib/os.py'
    b.installed[PLACE + 'python3.13/lib-dynload/README.TXT'] = SDOS / 'README.TXT'
    b.installed[PLACE + 'python3.13/site-packages/README.TXT'] = SDOS / 'README.TXT'
    return [], [str(program)]
