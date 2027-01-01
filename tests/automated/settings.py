"""What is tested: the variations of the data partition, and the names and passwords of a run."""
import os
import secrets
import string
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ARCH = os.environ.get('ARCH', 'x86_64')        # or i686
DIST = ROOT / 'dist' / ARCH

SYSTEM_MB, DATA_MB = 512, 128
# The DAK reset encrypts every block of the partition again: about 1 MB in 15 s in QEMU without KVM.
SMALL = {'SDOS_DATA_SIZE_MB': '64'}

# Each one is a job of its own on GitHub, and is tested without and with a journal.
VARIANTS = {
    'sdfs': ('SDFS', {}),
    'sdfs-encrypted': ('SDFS encrypted', {'SDFS_ENCRYPTION': 'aes256-gcm', **SMALL}),
    'sdfs-compressed': ('SDFS compressed', {'SDFS_COMPRESSION': 'rle'}),
    'sdfs-encrypted-compressed': ('SDFS encrypted and compressed',
                                  {'SDFS_ENCRYPTION': 'aes256-gcm', 'SDFS_COMPRESSION': 'rle', **SMALL}),
}


def password():
    """Letters and digits only: every keyboard layout types them the same way."""
    return ''.join(secrets.choice(string.ascii_letters + string.digits) for _ in range(14))


class Accounts:
    """Random for every image. They may be in the log: the image is thrown away after the test."""
    def __init__(self):
        self.first, self.second = 'automated', 'tester'
        self.passwords = {'automated': password(), 'tester': password(), 'root': password()}
        self.data = password()

    def describe(self):
        return ['%s: %s' % item for item in self.passwords.items()] + ['data partition: ' + self.data]
