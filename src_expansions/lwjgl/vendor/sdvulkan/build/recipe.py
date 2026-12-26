"""VULKAN.BIN for SDOS (x86_64): what GPU VULKAN starts. OpenGL, Vulkan and the window are those of ../lwjgl/build/java."""
import importlib.util
from pathlib import Path

ROOT = Path('vendor/sdvulkan')


def musl():
    spec = importlib.util.spec_from_file_location('sdos_musl', 'vendor/musl/build/recipe.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def prepare(b):
    library = musl()
    sysroot = library.sysroot(b)
    script = ROOT / 'build/build.sh'
    output = Path('build/vendor/sdvulkan/x86_64/VULKAN.BIN')
    headers = [f for d in ('GUI/CORE/GUI.BIN', 'LIBS', 'DRIVERS/GPU/RADEON.LIB') for f in library.files(Path('src/files/SDOS') / d) if f.suffix == '.h']
    inputs = [*library.files(ROOT), *library.files(Path('vendor/lwjgl/build/java')), *headers, *library.tools(), sysroot]
    b.cached_command(output, inputs, ['bash', str(script), str(sysroot), str(output)], 'Building the Vulkan test')
    return [], [str(output)]
