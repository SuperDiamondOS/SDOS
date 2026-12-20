"""Select pinned upstream Pi firmware or snapshot an explicitly supplied bundle."""
import hashlib
import json
import os
from pathlib import Path
import re
import urllib.parse
import urllib.request

FILES = ('bootcode.bin', 'start.elf', 'fixup.dat', 'bcm2708-rpi-b-plus.dtb',
         'LICENCE.broadcom', 'COPYING.linux')
LIMIT = 16 * 1024 * 1024


def download(url):
    with urllib.request.urlopen(url, timeout=60) as response:
        data = response.read(LIMIT + 1)
    if not data or len(data) > LIMIT:
        raise ValueError('Empty or oversized firmware download: ' + url)
    return data


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(path.name + '.new')
    temporary.write_bytes(data)
    temporary.replace(path)


def prepare(env=None):
    env = os.environ if env is None else env
    vendor = Path(__file__).resolve().parents[1]
    root = vendor.parents[1]
    metadata = json.loads((vendor / 'vendor.json').read_text())
    cache = root / 'build/vendor/rpi-firmware'
    custom = env.get('PI_FIRMWARE_PATH', '').strip()
    version = env.get('PI_FIRMWARE_VERSION', '').strip() or metadata['version']
    if custom:
        folder = Path(custom).expanduser().resolve()
        if not (folder / 'start.elf').is_file() and (folder / 'boot').is_dir():
            folder /= 'boot'
        missing = [name for name in FILES if not (folder / name).is_file()]
        if missing:
            raise ValueError('PI_FIRMWARE_PATH is missing: ' + ', '.join(missing))
        blobs = {name: (folder / name).read_bytes() for name in FILES}
        if any(not data or len(data) > LIMIT for data in blobs.values()):
            raise ValueError('Custom firmware contains an empty or oversized file')
        hashes = {name: hashlib.sha256(data).hexdigest() for name, data in blobs.items()}
        identity = hashlib.sha256(json.dumps(hashes, sort_keys=True).encode()).hexdigest()
        destination = cache / ('custom-' + identity)
        for name, data in blobs.items():
            if not (destination / name).is_file() or (destination / name).read_bytes() != data:
                write(destination / name, data)
        selection = {'source': str(folder), 'version': 'custom', 'sha256': hashes}
    else:
        if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9_.+-]*', version):
            raise ValueError('PI_FIRMWARE_VERSION must be an upstream commit or tag')
        refs = cache / 'refs' / (version + '.json')
        if re.fullmatch(r'[0-9a-fA-F]{40}', version):
            commit = version.lower()
        elif refs.is_file():
            commit = json.loads(refs.read_text())['commit']
        else:
            info = json.loads(download('https://api.github.com/repos/raspberrypi/firmware/commits/'
                                       + urllib.parse.quote(version, safe='')))
            commit = info['sha']
            if not re.fullmatch(r'[0-9a-f]{40}', commit):
                raise ValueError('Upstream did not resolve firmware version to a commit')
            write(refs, json.dumps({'commit': commit}).encode())
        if not re.fullmatch(r'[0-9a-f]{40}', commit):
            raise ValueError('Invalid cached firmware commit')
        destination = cache / commit
        lock = destination / 'firmware.json'
        hashes = json.loads(lock.read_text())['sha256'] if lock.is_file() else {}
        if commit == metadata['version']:
            hashes.update(metadata['sha256'])
        for name in FILES:
            target = destination / name
            original = vendor / name
            if name == 'COPYING.linux':
                original = vendor / 'licenses/COPYING.linux'
            if target.is_file():
                data = target.read_bytes()
            elif commit == metadata['version'] and original.is_file():
                data = original.read_bytes()
            else:
                print('Downloading Pi firmware ' + commit + ': ' + name, flush=True)
                data = download('https://raw.githubusercontent.com/raspberrypi/firmware/' + commit + '/boot/' + name)
            digest = hashlib.sha256(data).hexdigest()
            if name in hashes and digest != hashes[name]:
                raise ValueError('Firmware checksum mismatch: ' + str(target))
            hashes[name] = digest
            if not target.exists():
                write(target, data)
        selection = {'source': metadata['repository'], 'version': commit, 'requested': version, 'sha256': hashes}
    write(destination / 'firmware.json', (json.dumps(selection, indent=2) + '\n').encode())
    print('Pi firmware: ' + selection['version'] + ' (' + selection['source'] + ')', flush=True)
    return [destination / name for name in (*FILES, 'firmware.json')]
