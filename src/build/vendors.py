"""Dispatch vendor-owned recipes; adding a recipe needs no central switch."""
import importlib.util
from pathlib import Path
import re

def prepare(b, name):
    if not name:
        return [], []
    if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9_-]*', name):
        raise ValueError('Invalid vendor name: ' + name)
    path = Path('vendor') / name / 'build/recipe.py'
    if not path.is_file():
        raise ValueError('Missing vendor recipe: ' + str(path))
    spec = importlib.util.spec_from_file_location('sdos_vendor_' + name.replace('-', '_'), path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.prepare(b)
