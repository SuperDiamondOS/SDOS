# Native read-only optical transport

`ATAPI.LIB` contains native IDE PIO and AHCI PACKET transports. Optical discovery
and I/O are entirely in this library, not a duplicate kernel bootstrap copy.
The disk-driver loader pins it, calls `disk_enumerate`, and registers the returned
read-only device callbacks after the boot FAT32 filesystem is available.

- Standard legacy IDE channels and PCI IDE native I/O BARs, master and slave.
- PCI class 01/06/01 AHCI controllers, only ATAPI-signature ports. Checks BIOS
  ownership, stops/rebases only idle optical ports, uses bounded polled commands
  and pinned low-4GiB identity DMA buffers. ATA hard-disk ports are untouched.
- IDENTIFY PACKET DEVICE, TEST UNIT READY, REQUEST SENSE, READ CAPACITY(10),
  READ(10), optional MMC GET CONFIGURATION media profile.
- 2048-byte native sectors exposed safely through 512-byte logical disk reads.
- Read-only callbacks; no writes, eject, channel reset or firmware/BIOS calls.
- Empty drives remain registered with NO_MEDIA. Polls and packet phases are
  bounded; one unit-attention retry is allowed. Native-sector cache is discarded
  on sense/error/capacity refresh, and TUR checks for media change before reuse.
- `disk_driver`, `disk_enumerate`, `optical_info` and `disk_media` are executable KLIB exports.
  `disk_media(location, out)` returns 1 for a valid drive (including no media).
  Storage rescan must call it before discovery to refresh NO_MEDIA/capacity.

## Coverage

QEMU `ide-cd` on legacy IDE and ICH9 AHCI, with a generated ISO and an empty
drive, is tested by `tests/optical_guest_test.sh`. Host protocol-error regressions are in
`tests/optical_test.sh`. The production relocated library loader is exercised
by `tests/optical_loader_test.sh` (no privileged I/O on the host).

The Lenovo G510 internal SATA DVD drive has not been tested on hardware. AHCI
support currently requires an already linked ATAPI device, a 32-bit ABAR and
identity-mapped DMA buffers below 4GiB. BIOS ownership refusal, busy ports and
stuck engines fail boundedly instead of resetting the controller. No port
multipliers, optical boot, UDF, audio-CD extraction, decryption or burning.

Protocol reference: [T13 ACS-3 draft](https://read.seas.harvard.edu/cs161/2020/pdf/ata-atapi-8.pdf).
AHCI reference: [Intel AHCI 1.3.1](https://www.intel.com/content/dam/www/public/us/en/documents/technical-specifications/serial-ata-ahci-spec-rev1-3-1.pdf).
