"""An ISO 9660 image that is a disk image too: for a CD or DVD, and for a USB stick.

Its beginning is a disk with an MBR and one FAT32 partition, and the sectors before the partition,
which an MBR leaves free, hold what makes it a CD:

    0                MBR, for a BIOS that starts it from a USB stick
    32 KiB           the descriptors of ISO 9660, its only folder and the boot catalog (El Torito)
    start of the     the partition, which is also the file SDOS.IMG of the CD and what a UEFI
    partition        starts from; BOOT2 is in its reserved sectors

From a CD the loaders copy all of that into memory (read_cd in src/bootldr)."""
import os
import struct
import time

BLOCK = 2048                            # a sector of a CD
SECTORS = BLOCK // 512
RESERVED = 192                          # sectors of the FAT32 volume before its tables
LOADER = 32                             # where BOOT2 is in them, as on an installed disk
DESCRIPTOR, BOOT_RECORD, END, PATHS_L, PATHS_M, ROOT, CATALOG, LOADER_BLOCK, README_BLOCK = range(16, 25)
PAD = 150                               # empty sectors at the end: some drives read too far
README = ('SDOS installer\r\n\r\n'
          'Write this image to a CD or DVD, or sector by sector to a USB stick, and start the computer\r\n'
          'from it. On a CD it is read into memory first.\r\n\r\n'
          'It asks before it erases anything. Make a backup of your files first all the same.\r\n')


def both(value, form):
    return struct.pack('<' + form, value) + struct.pack('>' + form, value)


def record(name, block, size, when, folder=False):
    date = bytes((when.tm_year - 1900, when.tm_mon, when.tm_mday, when.tm_hour, when.tm_min, when.tm_sec, 0))
    data = b'\0' + both(block, 'I') + both(size, 'I') + date + bytes((2 if folder else 0, 0, 0)) + both(1, 'H') + bytes((len(name),)) + name
    data += b'\0' * ((len(data) + 1) % 2)
    return bytes((len(data) + 1,)) + data


def descriptor(blocks, when, label):
    text = lambda value, size: value.encode('ascii').ljust(size)
    date = time.strftime('%Y%m%d%H%M%S00', when).encode('ascii') + b'\0'
    never = b'0' * 16 + b'\0'
    data = (b'\1CD001\1\0' + text('', 32) + text(label, 32) + bytes(8) + both(blocks, 'I') + bytes(32) + both(1, 'H') * 2 + both(BLOCK, 'H') +
            both(10, 'I') + struct.pack('<II', PATHS_L, 0) + struct.pack('>II', PATHS_M, 0) + record(b'\0', ROOT, BLOCK, when, True) +
            text('', 128 * 4) + text('', 37 * 3) + date + date + never + never + b'\1')
    return data.ljust(BLOCK, b'\0')


def catalog(partition):
    def entry(block, sectors):
        return struct.pack('<BBHBBHI20x', 0x88, 0, 0, 0, 0, sectors, block)
    head = bytearray(struct.pack('<BBH24sHBB', 1, 0, 0, b'SDOS', 0, 0x55, 0xaa))
    struct.pack_into('<H', head, 28, -sum(struct.unpack('<16H', head)) & 0xffff)
    # One sector means "to the end" for a UEFI: the field is too small for the whole volume.
    return bytes(head) + entry(LOADER_BLOCK, SECTORS) + struct.pack('<BBH28s', 0x91, 0xef, 1, b'UEFI') + entry(partition, 1)


def write(output, volume, start, dist, label='SDOS_INSTALLER'):
    """"volume" is the image of the FAT32 partition, made with RESERVED sectors, for the sector "start"."""
    size, when = volume.stat().st_size, time.gmtime()
    if start % SECTORS or start < (README_BLOCK + 1) * SECTORS or size % BLOCK:
        raise ValueError('The partition does not fit the sectors of a CD')
    boot = dist / 'bootldr' / 'mbr'
    boot2 = (boot / 'boot2.bin').read_bytes()
    if not 0 < len(boot2) <= (RESERVED - LOADER) * 512:
        raise ValueError('BOOT2 has no room before the FAT32 tables')
    with volume.open('rb') as file:
        if struct.unpack_from('<H', file.read(512), 14)[0] < RESERVED:
            raise ValueError('The FAT32 volume has too few reserved sectors')
    mbr, cd = bytearray((boot / 'mbr_boot_rec.bin').read_bytes()), bytearray((boot / 'cd_boot_rec.bin').read_bytes())
    if len(mbr) != 512 or len(cd) != 512 or mbr[432:436] != b'SDR1' or cd[504:508] != b'SDC1':
        raise ValueError('Wrong boot sectors in ' + str(boot))
    struct.pack_into('<I', mbr, 428, start + LOADER)
    struct.pack_into('<I', mbr, 440, int.from_bytes(os.urandom(4), 'little') or 1)
    struct.pack_into('<B3sB3sII', mbr, 446, 0x80, b'\xfe\xff\xff', 0x0c, b'\xfe\xff\xff', start, size // 512)
    struct.pack_into('<I', cd, 500, (start + LOADER) // SECTORS)
    partition = start // SECTORS
    blocks = partition + size // BLOCK + PAD
    readme = README.encode('ascii')
    parts = {0: bytes(mbr), DESCRIPTOR: descriptor(blocks, when, label),
             BOOT_RECORD: b'\0CD001\1' + b'EL TORITO SPECIFICATION'.ljust(64, b'\0') + struct.pack('<I', CATALOG),
             END: b'\xffCD001\1',
             PATHS_L: struct.pack('<BBIHBB', 1, 0, ROOT, 1, 0, 0), PATHS_M: struct.pack('>BBIHBB', 1, 0, ROOT, 1, 0, 0),
             ROOT: (record(b'\0', ROOT, BLOCK, when, True) + record(b'\1', ROOT, BLOCK, when, True) +
                    record(b'README.TXT;1', README_BLOCK, len(readme), when) + record(b'SDOS.IMG;1', partition, size, when)),
             CATALOG: catalog(partition), LOADER_BLOCK: bytes(cd), README_BLOCK: readme}
    with output.open('xb') as iso:
        iso.truncate(blocks * BLOCK)
        for block, data in parts.items():
            if len(data) > BLOCK:
                raise ValueError('Too much data for a sector of the CD')
            iso.seek(block * BLOCK)
            iso.write(data)
        iso.seek(partition * BLOCK)
        with volume.open('rb') as file:
            while chunk := file.read(8 << 20):
                iso.write(chunk)
        iso.seek(partition * BLOCK + LOADER * 512)
        iso.write(boot2)
        iso.flush()
        os.fsync(iso.fileno())
