"""Unit-owned data generation, independent of compilation and volume layout."""
import hashlib
import importlib.util
from pathlib import Path, PurePosixPath

from source_tree import expansion_names


def relative_name(value):
    if not isinstance(value, str):
        raise ValueError('Generated destination must be a relative POSIX path')
    path = PurePosixPath(value)
    if (not value or value == '.' or str(path) != value or path.is_absolute()
            or any(p in ('.', '..') or p.endswith((' ', '.')) for p in path.parts)
            or any(ord(c) < 32 or c in '\\:*?"<>|' for c in value)):
        raise ValueError('Invalid generated destination: ' + value)
    return value


def generate_units(units, cache_root, env):
    """Return filesystem files and external artifacts from selected units only.

    Hooks export generate(cache_dir, env) and return dictionaries named
    filesystem/artifacts, mapping relative destinations to files in cache_dir.
    They run on each full build and own their incremental/credential policy.
    """
    names = expansion_names(env.get('EXPANSIONS', ''))
    selection = ('expansions-' + hashlib.sha256(';'.join(names).encode()).hexdigest()
                 if names else 'base')
    result = {'filesystem': {}, 'artifacts': {}}
    seen = {key: set() for key in result}
    for unit, cfg in units:
        if not cfg.get('SDOS_GENERATOR'):
            continue
        unit = Path(unit)
        hook = unit / relative_name(cfg['SDOS_GENERATOR'])
        if not hook.resolve().is_relative_to(unit.resolve()):
            raise ValueError('Generator hook escapes unit: ' + str(hook))
        cache = Path(cache_root) / selection / unit.relative_to('src/files')
        spec = importlib.util.spec_from_file_location('sdos_unit_generator', hook)
        if spec is None or spec.loader is None:
            raise ValueError('Invalid generator hook: ' + str(hook))
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        generated = module.generate(cache, dict(env))
        if not isinstance(generated, dict) or set(generated) != set(result):
            raise ValueError('Generator must return filesystem and artifacts mappings')
        for group, files in generated.items():
            if not isinstance(files, dict):
                raise ValueError('Generator output group must be a mapping: ' + group)
            for name, source in files.items():
                relative_name(name)
                source = Path(source)
                if not source.resolve().is_relative_to(cache.resolve()) or not source.is_file():
                    raise ValueError('Generated source missing or outside unit cache: ' + str(source))
                if name.casefold() in seen[group]:
                    raise ValueError('Duplicate generated destination: ' + name)
                seen[group].add(name.casefold())
                result[group][name] = source
    return result['filesystem'], result['artifacts']
