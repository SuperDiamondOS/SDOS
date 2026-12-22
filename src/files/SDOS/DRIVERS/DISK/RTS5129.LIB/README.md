# RTS5129 SD Reader

Native loadable SDOS disk driver for USB VID `0bda`, PID `0129`, including
the Realtek reader detected in the Lenovo G510 report. This is a vendor
register/SD protocol driver, not a USB mass-storage/SCSI adapter.

## Interface

- `disk_usb_bind(const struct UsbDeviceHost*)`: validate and retain a pinned
  version-1 host interface. Returns 1 on success, 0 on rejection. No hardware
  access, enumeration or initialization occurs here.
- `disk_driver()`: disk ABI 1, USB bus, enumeration only, `attach == NULL`.
- `disk_enumerate(index, binding, media, name)`: dense host discovery, maximum
  four readers. Returns 1 for a reader, 0 at the end, negative on errors.
  An empty or uninitialized reader is still registered as removable SD with
  `STORAGE_NO_MEDIA`. Its diagnostic error distinguishes initialization failure.
- `disk_media(location, media)`: explicit rescan. Empty-reader first insertion
  and card exchanges inside a still-connected reader are supported.
- `disk_media_state(location, DiskMediaState*, rescan)`: reports a monotonically
  changing media epoch. Observation (`rescan=0`) never activates replacement
  media; explicit rescan may initialize it. Epoch changes are reported even
  when capacity, volume label and write-protect flags are identical.
- `rtsx_info(location, RtsxInfo*)`: cached diagnostics; caller initializes
  `size`. Reports RCA, logical sector capacity, raw CID/CSD, addressing mode,
  read-only status and reasons (physical lock, CSD permanent/temporary protect,
  missing write command class), last error, and transport quarantine. No USB
  polling is performed by this diagnostic export. Optional appended fields
  report the last response IN's requested, meaningful minimum and actual byte
  counts. Original 64-byte callers retain version 1 and receive only that prefix;
  larger callers receive the current structure, with `size` indicating bytes
  written. No CLI changes are required.
- `disk_media_present(location)`: cached/MMIO-only loss observation, returning
  1 for cached-ready media on a live USB handle, 0 for known absence, or -1 for
  quarantine/unknown location. No USB commands, delays, locks or initialization.
  The host's `present` callback must also remain cached/MMIO-only. This detects
  whole-reader loss, not an idle card-only eject from a connected reader.
  A positive observation never authorizes required SYS/DATA recovery.

Disk locations are `0x10000 | UsbDeviceInfo.location`, separating these devices
from bootstrap USB disks. Raw USB locations/handles remain host-owned. A library
and its host must remain pinned while any disk callbacks exist.

## Supported Operation

SD standard-capacity (CSD v1, byte addressing) and SDHC/SDXC-compatible CSD v2
(block addressing), 512-byte sectors, 3.3 V, one-bit SD20 bus, nominal 25 MHz.
Initialization uses CMD0, CMD8, CMD55/ACMD41, CMD2, CMD3, CMD9, CMD7, CMD16 when
needed, and CMD13. No 1.8 V voltage switch or UHS tuning is attempted.

PIO uses the reader's ping-pong buffer with checked CMD17/CMD24 transactions.
Writes wait for CMD13 READY_FOR_DATA/TRAN, check SD errors, and are never retried
automatically. Physical write-protect and CSD permanent/temporary write-protect
are enforced. All transfers check actual byte counts. Register responses require
every meaningful byte but permit omitted trailing four-byte-alignment padding.
Command OUT, PIO sector data and DMA data still require exact completion counts.
Negative or over-request counts still quarantine the transport. USB bulk buffers are
16-byte aligned; multiblock streaming uses pinned 1024-byte bounce buffers.
Counts/addresses are checked
before use, with a maximum capacity of 2^32 logical sectors (2 TiB).

CMD18/CMD25 multiblock requests support up to 64 sectors (32 KiB), with checked
DMA counts, completion response, CRC status, CMD12 stop, and CMD13 write-ready
status. Presence and CID/write-protect checks bracket writes once per request,
not once per sector inside a burst. The fresh status returned by the start batch
avoids an extra EP0 poll when complete; pending commands keep full timeouts.

No MMC/eMMC, SDIO, Memory Stick, xD, SDUC, four-bit bus, UHS, interrupt-driven
hotplug, or ATA SMART support. SD CID/CSD are not SMART health measurements.
Filesystem support, such as FAT32 versus exFAT, is separate from the disk driver.

## Removal Safety

The driver checks card presence, the reader's latched SD change bit, and live
physical write-protect before I/O. It verifies CID using CMD7/CMD10 before every
write and during explicit rescan, including same-capacity replacements. Removal
or SD errors mark media offline immediately; no write is retried. `MOUNT RESCAN`
can initialize a newly inserted external SD card in the same live USB reader.

Explicit activation requires two live present samples 10 ms apart, with a
100 ms settling-delay budget plus USB callback time. One safe initialization
retry is permitted for completed transport/SD failures while the card remains
offline; this never retries sector writes. Presence and the change latch are
checked again before publishing ready, so an exchange during initialization
cannot be silently acknowledged. Ordinary observations never debounce, activate
new media or trigger a periodic full rescan. Empty-reader diagnostics retain an
absence reason rather than reporting success.

This requires the matching kernel media-epoch support: it retires stale external
mounts, assigns fresh volume IDs, invalidates directory/permission/read caches,
and discards dirty FAT cache entries without writing them to replacement media.
`MOUNT DISKS` reports Read-only / Read-write / No media / Unknown. Volume access
is listed separately because a mount can also be explicitly read-only. Changing
the physical lock conservatively invalidates old mounts; rescan to remount.

Completed short USB transfers fail the current request and offline the medium.
Reader-local FIFO/FSM cleanup and explicit rescan can recover them; a failed
write is never replayed. Cleanup failures propagate instead of being ignored.
Negative USB errors, impossible byte counts, disconnected/replaced USB handles
and unsafe DMA ownership remain quarantined until the host can confirm safe
retirement. The current version-1 host has no such recovery callback, so these
cases still require reboot. A new handle alone is not retirement confirmation.
No additional register cleanup or DMA-buffer reuse occurs after ambiguity.
SD card insertion is not
the same as unplugging the entire USB reader. No controller reset is attempted.
No software can guarantee identity detection for indistinguishable cloned CIDs
or a controller that loses all card-change indications. The final physical
exchange between identity verification and a command is also hardware-dependent.
Unexpected removal during writes can leave filesystem damage; discarded dirty
metadata is intentionally not replayed. Back up cards and unmount before removal
whenever possible.

Required SYS/DATA mounts are never replaced through generic rescan. The kernel's
separate recovery contract can resume a required native USB disk only after safe
transport reconnection, matching capacity/transport identity, MBR signature and
partition ranges, and exact saved BPB identities for all required volumes on it.
The current verifier handles MBR FAT32 required volumes, not GPT/superfloppy
required-volume recovery. RTS USB-reader disconnect recovery itself is not
implemented; a required volume on this reader therefore remains paused. These
limits do not prevent external SD card hot-swap inside the connected reader.

Error codes in `RtsxInfo.last_error`: 0 success, -1 USB/short transfer, -2 timeout,
-3 SD response/CRC/state error, -4 absent or quarantined, -5 unsupported card
or conflicting/over-current state, -6 write-protected, -7 concurrent operation,
-8 card identity/change event detected.
Invalid I/O ranges are rejected before issuing SD commands. Reentrant I/O does
not spin or interleave register sequences.

## Verification

Run from the repository root in Debian:

```sh
sh tests/rtsx_test.sh
sh tests/rtsx_recovery_test.sh
sh tests/rtsx_probe_test.sh
sh tests/rtsx_response_test.sh
sh tests/rtsx_copy_budget_test.sh
sh tests/rtsx_media_test.sh
sh tests/rtsx_mount_test.sh
python3 tests/rtsx_build.py
sh tests/rtsx_loader_test.sh
```

The tests model vendor packets, SD initialization, sector I/O, errors, capacity,
write protection and removal. Literal EP0 wire addresses and CSD/status bytes
are checked independently of driver encoding. Recovery tests distinguish safe
short completions from ambiguous failures, cover failed cleanup and reattach,
and assert pinned buffers do not change while quarantined.
Response tests independently decode wire command kinds, exercise unpadded
initialization and I/O responses, and cover 131 length boundaries per width.
Missing meaningful bytes still fail recoverably; padding omission never excuses
a short sector/DMA payload. Original and extended diagnostic layouts also run
through the real production ELF loaders.

The burst budget test reports USB transactions for 64 sectors: 384 read / 1216
write in single-sector calls, versus 43 read / 57 write in one 64-sector burst.
Its modeled card stays busy for two 10 ms polls per write request, producing
1280 ms versus 20 ms of delay respectively. These are deterministic protocol
counts and simulated delays, not hardware throughput. Two-sector reads have the
same total transaction count as single-sector reads because of CMD18/CMD12
overhead; larger contiguous batches amortize it. No timeout ceiling has been
shortened. Each live card-status check uses two bulk transactions instead of
three EP0 requests, without a time-based cache. Completed SD command responses
are coalesced with the initial status snapshot; pending snapshots are discarded
and fetched fresh after the unchanged bounded wait.

The real FAT/disk source-read fixture byte-verifies 64 KiB without writes.
With one-sector clusters, 4 KiB/32 KiB requests use 958/636 USB transactions
(previously 1429/925); with eight-sector clusters they use 502/180 (previously
745/241). Live card checks remain 355/271 and 129/45 respectively. This fixture
excludes destination writes, user permission lookup, GUI and physical timing.
Probe regressions cover empty-reader insertion, explicit rescan, bouncing
detect, transient initialization failure, change during initialization, live
write protection and non-retryable ambiguous transport failure.

The real disk/FAT/volume stack is tested against
same-capacity card swaps, dirty-cache discard, stale volume IDs, repeated remounts,
and required SYS+DATA original-identity recovery. Busy/yield tests verify that
recovery does not enter beneath an in-flight storage callback. Healthy required
monitoring performs no sector reads. Both ELF modules also execute through SDOS's real
32-bit/64-bit library loaders against an empty-reader mock. On a Lenovo G510
(0bda:0129, SDHC card) detection, initialization, mounting and reads work: a 7.8 MB
file read twice gave identical checksums at about 1.6 MB/s. Two hardware facts found there are enforced by the test model:
EP0 register reads return no data, so registers are read with bulk READ_REG
commands; and after a data stage the reader only answers a final CHECK, so no
READ may follow it in the same batch. Writes are still unverified on hardware. Test with a backed-up card first.

GPL-2.0-only derivative of the Linux v6.12 Realtek driver. See `licenses/` and
`vendorcfg.json`; package-local notices are included by the normal license build.
