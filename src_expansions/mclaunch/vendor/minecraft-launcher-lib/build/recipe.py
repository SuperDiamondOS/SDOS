"""minecraft-launcher-lib: Python files only, installed beside the launcher that uses them."""
from pathlib import Path

ROOT = Path('vendor/minecraft-launcher-lib')


def prepare(b):
    for path in sorted((ROOT / 'minecraft_launcher_lib').rglob('*')):
        if path.is_file() and '__pycache__' not in path.parts:
            b.installed['SDOS/PROGRAMS/MCLAUNCH/' + path.relative_to(ROOT).as_posix()] = path
    b.license_inputs.add(ROOT)
    return [], []
