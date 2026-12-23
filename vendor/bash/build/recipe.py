"""GNU Bash for SDOS (/SDOS/TERM/TOOLS/BASH.BIN, x86_64), built on vendor/musl."""
import importlib.util
from pathlib import Path

ROOT = Path('vendor/bash')


def musl():
    spec = importlib.util.spec_from_file_location('sdos_musl', 'vendor/musl/build/recipe.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def prepare(b):
    library = musl()
    sysroot = library.sysroot(b)
    script = ROOT / 'build/sdos/build.sh'
    output = Path('build/vendor/bash/x86_64/BASH.BIN')
    inputs = [*library.files(ROOT, skip=('licenses', 'build')), *library.files(ROOT / 'build/sdos'), *library.tools(), sysroot]
    b.cached_command(output, inputs, ['sh', str(script), str(sysroot), str(output)], 'Building vendor bash')
    return [], [str(output)]
