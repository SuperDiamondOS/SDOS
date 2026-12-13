"""Bootloader-owned image requirements consumed by the generic volume writer."""
import json
import os
from pathlib import Path, PurePosixPath


def relative_path(value):
    path = PurePosixPath(value)
    if (not value or str(path) != value or path.is_absolute() or '..' in path.parts
            or any(ord(c) < 32 or c in '\\:*?"<>|' for c in value)):
        raise ValueError('Invalid package profile path: ' + str(value))
    return value


def profiles():
    source = Path(os.environ.get('SDOS_SOURCE_ROOT', Path(__file__).resolve().parents[1]))
    result = {}
    for path in sorted((source / 'bootldr').rglob('package.json')):
        data = json.loads(path.read_text(encoding='utf-8'))
        name = data['mode']
        if name in result:
            raise ValueError('Duplicate package mode: ' + name)
        relative_path(data['output'])
        for excluded in data.get('staging_excludes', []):
            relative_path(excluded)
        if '/' in data['output']:
            raise ValueError('Package output must be an image filename')
        required = list(data.get('required', []))
        for key in ('mbr_template', 'reserved_payload'):
            if key in data:
                required.append(data[key])
        for target, incoming in data.get('system_files', {}).items():
            relative_path(target)
            if target.split('/')[0].casefold() == 'noinclude':
                raise ValueError('Boot files cannot be installed under noinclude')
            if incoming.casefold() == 'filesystem/noinclude' or incoming.casefold().startswith('filesystem/noinclude/'):
                raise ValueError('Boot profiles cannot repackage noinclude files')
            required.append(incoming)
        for target, incoming in data.get('license_files', {}).items():
            relative_path(target)
            relative_path(incoming)
            if not target.casefold().startswith('sdos/licenses/'):
                raise ValueError('Profile notices must be installed under SDOS/LICENSES')
        data['required'] = list(dict.fromkeys(relative_path(p) for p in required))
        result[name] = data
    return result


def profile(mode):
    try:
        return profiles()[mode]
    except KeyError:
        raise ValueError('Unsupported package mode: ' + mode) from None
