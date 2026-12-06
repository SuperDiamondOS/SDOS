# Pinned RTS5129 cached diagnostics

## Safe User Commands

Run `DISKCLI READER` immediately after boot, before REFRESH/RESCAN. It only
copies the kernel-pinned reader's cached state; it does not open a private
library, check media, send USB commands, initialize cards, reset devices,
write sectors, or clear DMA quarantine. Non-reader disks show Not supported.

Optional: `DISKCLI READER -o /home/root/RTS5129.TXT` writes the same report to
that explicit ordinary file, replacing it if it exists. Choose a writable
system/data path, not the failing SD card. The console-only command does not
write a report file. The report includes the card CID (a device identifier).

Return the complete report. It contains disk ID/bus/location/provider, cached
flags/error, requested/required/actual response lengths, RCA, sectors, CID/CSD,
and the latest explicit initialization attempt's stage/command/error/response.
That initialization snapshot survives normal media polling. It is not a trace
or a diagnosis of a hardware defect; response fields describe the last response
IN completion and may predate an error in a different transport operation.

## Implementation

- New operation STORAGE_READER=24 uses a separate StorageReaderRequest;
  StorageRequest, KernelApi, DiskOps and DiskDriver layouts are unchanged.
- The loader registers the already-pinned rtsx_info callback on attached and
  enumerated disks, including no-media readers. Replacement/reset clears it.
- The storage handler validates both request sizes and returns END,
  UNSUPPORTED, BUSY or the cached report without media checks or rescans.
- Existing RtsxInfo fields retain their offsets. 64-, 76- and 80-byte caller
  buffers remain bounded; initialization fields start at byte 80, beyond the
  old x64 tail padding. Older exports remain queryable by the new kernel/CLI.
- Driver changes are diagnostic state assignments only. No SD initialization
  sequence, USB transaction, retry, reset or quarantine policy was altered.

## Files

- src/files/SDOS/LIBS/KERNEL.LIB/storage_reader.h (new public request/payload)
- src/kernel/core/disk/disk_driver.h
- src/kernel/core/disk/disk.c
- src/kernel/core/disk/drivers.c
- src/kernel/core/disk/fs_dispatch.c
- src/files/SDOS/DRIVERS/DISK/RTS5129.LIB/rtsx.h
- src/files/SDOS/DRIVERS/DISK/RTS5129.LIB/rtsx.c
- src/files/SDOS/TERM/TOOLS/DISKCLI.BIN/main.c
- tests/disk_presence_loader_test.c
- tests/storage_test.c
- tests/disk_tools_test.c
- tests/rtsx_response_test.c
- tests/rtsx_probe_test.c

## Verification

All five targeted WSL Debian scripts passed on both 32- and 64-bit builds:

- tests/disk_presence_loader_test.sh: pinned callback on attach/enumerate,
  absent export, cached no-I/O query, replacement/reset clearing; ASan/UBSan
  and strict freestanding disk/loader compilation.
- tests/rtsx_response_test.sh: response padding regressions and bounded
  64-/76-/80-byte legacy diagnostic buffers; ASan/UBSan.
- tests/rtsx_probe_test.sh: saved initialization failure survives polling;
  quarantined diagnostic query adds no controls/transfers/delays; ASan/UBSan.
- tests/disk_tools_test.sh: READER output, signed INT_MIN, CID/CSD, explicit
  file export, export failure, busy/unsupported, invalid option rejection;
  ASan/UBSan plus DISKCLI/DISKMGR freestanding links.
- tests/storage_test.sh: request size/null validation, unsupported/end,
  non-superadmin cached access to a no-media reader; existing storage tests
  also passed with and without optional filesystem libraries; ASan/UBSan.

These tests use mocked devices only. The existing DISKMGR i386 linker emitted
its nonfatal RWX-segment warning; all scripts exited successfully.
Final full x64 build and packaging are intentionally left to main. No SVCMNGR,
service_manager tests, or package images were edited by this task.
