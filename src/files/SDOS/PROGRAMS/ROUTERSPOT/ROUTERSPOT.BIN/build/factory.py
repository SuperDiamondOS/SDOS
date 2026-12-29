#!/usr/bin/env python3
"""Generate ROUTERSPOT stock settings and a headless manufacturing label."""
import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import sys
import tempfile

STOCK_PATH = 'home/_system/AppData/routerspot/stock_settings.json'
LABEL_PATH = 'routerspot/factory-label.txt'
DEFAULTS = {
    'version': 1,
    'setup_complete': 0,
    'kdf_rounds': 600000,
    'device_epoch': 1,
    'router_mode': 'ROUTER',
    'wan_port': 4294967295,
    'lan_ports': 0,
    'wifi_enabled': 1,
    'address': '192.168.8.1',
    'ssid': 'SDOS Router',
    'wifi_password': None,
    'wifi_mode': 1,
    'channel': 0,
    'admin_salt': '0' * 32,
    'admin_pbkdf2_sha256': '0' * 64,
    'port_macs': '0' * 96,
    'mode_locked': 0,
    'ethernet_locked': 0,
}


def unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError('Duplicate factory field: ' + key)
        result[key] = value
    return result


def read_json(path):
    try:
        data = json.loads(path.read_text(encoding='utf-8-sig'), object_pairs_hook=unique_object)
    except (UnicodeError, json.JSONDecodeError) as error:
        raise ValueError('Invalid factory JSON: ' + str(path)) from error
    if not isinstance(data, dict):
        raise ValueError('Factory settings must be a JSON object')
    unknown = set(data) - set(DEFAULTS)
    if unknown:
        raise ValueError('Unknown factory fields: ' + ', '.join(sorted(unknown)))
    return data


def printable(value, low, high):
    return (isinstance(value, str) and low <= len(value) <= high
            and all(32 <= ord(c) <= 126 for c in value))


def validate(settings):
    """Match the app's v1 storage/network limits, plus factory-only invariants."""
    if set(settings) != set(DEFAULTS):
        raise ValueError('Incomplete factory settings cache')
    for key, default in DEFAULTS.items():
        if type(default) is int and type(settings[key]) is not int:
            raise ValueError(key + ' must be an integer (not a JSON boolean)')
    for key in ('version', 'setup_complete', 'kdf_rounds', 'device_epoch',
                'admin_salt', 'admin_pbkdf2_sha256'):
        if settings[key] != DEFAULTS[key]:
            raise ValueError(key + ' must retain its factory default')
    for key in ('wifi_enabled', 'mode_locked', 'ethernet_locked'):
        if settings[key] not in (0, 1):
            raise ValueError(key + ' must be 0 or 1')
    if settings['router_mode'] not in ('ROUTER', 'NODE'):
        raise ValueError('router_mode must be ROUTER or NODE')
    wan, lan = settings['wan_port'], settings['lan_ports']
    if wan not in (*range(9), 4294967295) or not 0 <= lan <= 255:
        raise ValueError('wan_port must be 0, 1-8 or AUTO; lan_ports must be an 8-bit mask')
    if 1 <= wan <= 8 and lan & (1 << (wan - 1)):
        raise ValueError('A port cannot be both INPUT (WAN) and OUTPUT (LAN)')
    if not settings['wifi_enabled'] and not lan:
        raise ValueError('wifi_enabled=0 requires lan_ports > 0')
    if settings['router_mode'] == 'NODE' and (not settings['wifi_enabled'] or lan or not wan):
        raise ValueError('NODE requires Wi-Fi enabled, no LAN outputs, and a WAN input')
    address = settings['address']
    if not isinstance(address, str) or not re.fullmatch(r'[0-9]{1,3}(\.[0-9]{1,3}){3}', address):
        raise ValueError('address must be dotted-decimal IPv4')
    ip = [int(n) for n in address.split('.')]
    if any(n > 255 for n in ip) or not 0 < ip[0] < 224 or ip[0] == 127 or ip[3] in (0, 255):
        raise ValueError('address is not a usable host address')
    private = ip[0] == 10 or (ip[0] == 172 and 16 <= ip[1] <= 31) or ip[:2] == [192, 168]
    if settings['router_mode'] == 'ROUTER' and (not private or 100 <= ip[3] <= 163):
        raise ValueError('ROUTER address must be RFC1918 and outside DHCP host range 100-163')
    if not printable(settings['ssid'], 1, 32):
        raise ValueError('ssid must be 1-32 printable ASCII characters')
    if settings['wifi_mode'] not in (0, 1, 2) or not 0 <= settings['channel'] <= 11:
        raise ValueError('wifi_mode must be 0-2; channel must be 0-11')
    password = settings['wifi_password']
    if not isinstance(password, str):
        raise ValueError('wifi_password must be a string; omit it to generate one')
    if password or settings['wifi_mode'] == 1:
        if not printable(password, 8, 63) and not re.fullmatch(r'[0-9a-fA-F]{64}', password):
            raise ValueError('wifi_password must be 8-63 printable ASCII characters or 64 hex digits')
    if not isinstance(settings['port_macs'], str) or not re.fullmatch(r'[0-9a-fA-F]{96}', settings['port_macs']):
        raise ValueError('port_macs must contain exactly 96 hex digits')


def write_if_changed(path, content):
    data = content.encode('ascii')
    if path.is_file() and path.read_bytes() == data:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    # Restrictive temporary files and atomic replace avoid partially committed secrets.
    fd, temporary = tempfile.mkstemp(prefix=path.name + '.', dir=path.parent)
    try:
        with os.fdopen(fd, 'wb') as stream:
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, path)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)


@contextmanager
def generation_lock(directory):
    directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    lock = directory / '.generation.lock'
    try:
        fd = os.open(lock, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
    except FileExistsError:
        raise ValueError('Factory cache locked: ' + str(lock)
                         + '; after a crash, remove the lock only when no generator is running') from None
    os.close(fd)
    try:
        yield
    finally:
        lock.unlink()


def label_text(settings, stock_bytes):
    s = settings
    return ('ROUTERSPOT FACTORY NETWORK\n'
            + 'SSID: ' + s['ssid'] + '\n'
            + 'Wi-Fi password: ' + (s['wifi_password'] or '(none)') + '\n'
            + 'Wi-Fi enabled: ' + str(s['wifi_enabled']) + '\n'
            + 'Wi-Fi mode: ' + ('OPEN', 'PASSWORD', 'OTP')[s['wifi_mode']] + '\n'
            + 'Router mode: ' + s['router_mode'] + '\n'
            + 'Configured address: ' + s['address'] + '\n'
            + 'Mode locked: ' + str(s['mode_locked']) + '\n'
            + 'Ethernet locked: ' + str(s['ethernet_locked']) + '\n'
            + 'Stock SHA-256: ' + hashlib.sha256(stock_bytes).hexdigest() + '\n'
            + '\nKeep this label confidential. It is not an admin/setup credential.\n'
            + 'Identical flashed images share these Wi-Fi credentials.\n')


def generate(cache_dir, env):
    source = env.get('ROUTERSPOT_FACTORY_SETTINGS')
    if source:
        source = Path(source)
        if not source.is_absolute():
            source = Path(env.get('SDOS_PROJECT_ROOT', '.')) / source
        source = source.resolve()
        overrides = read_json(source)
        identity = 'custom-' + hashlib.sha256(str(source).encode('utf-8')).hexdigest()
    else:
        overrides, identity = {}, 'default'
    cache = Path(cache_dir) / identity
    stock = cache / 'stock_settings.json'
    label = cache / 'factory-label.txt'
    with generation_lock(cache):
        previous = read_json(stock) if stock.exists() else None
        if previous is not None:
            validate(previous)
        settings = dict(DEFAULTS, **overrides)
        if 'wifi_password' not in overrides:
            settings['wifi_password'] = previous['wifi_password'] if previous is not None else secrets.token_hex(12)
        validate(settings)
        content = json.dumps(settings, indent=2, ensure_ascii=True) + '\n'
        write_if_changed(stock, content)
        write_if_changed(label, label_text(settings, content.encode('ascii')))
    return {'filesystem': {STOCK_PATH: stock}, 'artifacts': {LABEL_PATH: label}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cache-dir', type=Path, required=True, help='Persistent credential cache, never a temp directory')
    parser.add_argument('--dist', type=Path, required=True, help='Staged image profile directory (not a device)')
    args = parser.parse_args()
    outputs = generate(args.cache_dir, os.environ)
    for group, files in outputs.items():
        for name, source in files.items():
            target = args.dist / group / name
            if not target.resolve().is_relative_to(args.dist.resolve()):
                raise ValueError('Factory destination escapes staging directory')
            write_if_changed(target, source.read_text(encoding='ascii'))
            print(str(target))


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError) as error:
        print('ROUTERSPOT factory generation failed: ' + str(error), file=sys.stderr)
        sys.exit(1)
