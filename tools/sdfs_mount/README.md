# Read-only SDFS FUSE mounter

Linux/WSL diagnostic tool using the **same `sdfs.c` engine as SDOS**, not a
second on-disk parser. It mounts an ordinary raw SDFS volume-image file. It
never formats or writes the original image, and refuses block/character
devices, FIFOs, directories and source symlinks. Do not use a live/changing
image; stop its VM or export a snapshot first.

## Build and mount

```sh
sudo apt-get install build-essential pkg-config libfuse3-dev fuse3
sh tools/sdfs_mount/build.sh
mkdir -p /tmp/sdfs-data
build/tools/sdfs-mount -f /path/to/SDOS_DATA.sdfs.img /tmp/sdfs-data
```

In another terminal, use `ls`, `stat`, `cat`, or copy files **out** of that
mount. Unmount using `fusermount3 -u /tmp/sdfs-data`; Ctrl+C also stops the
foreground mount. Omit `-f` to daemonize. `-d` enables FUSE diagnostics.
No `sudo` is normally needed to mount a file you can read. The mountpoint must
be an existing empty directory owned by the mounting user.

Without FUSE mounting, validate an image with:

```sh
build/tools/sdfs-mount --check /path/to/SDOS_DATA.sdfs.img
```

For a partition inside a combined disk-image file, provide its byte offset and
exact byte size; this tool does not guess partitions:

```sh
build/tools/sdfs-mount --offset 537919488 --size 134217728 -f os.img /tmp/sdfs-data
```

The numbers above are examples, not a discovery result. Use the actual MBR/GPT
partition geometry. Offset and size must be divisible by 512; default offset is
zero and default size is the remainder of the image. System FAT32 is not SDFS.

## Encrypted images

Both plain and `rle`-compressed images are read through the shared engine.
Encrypted `aes256-gcm` envelopes are detected automatically; unlock uses the
same `encrypted_io.c`/`encrypted_io_v2.c` and BearSSL implementation as the OS
and image builder. Both legacy dual-slot v1 and compact v2 are supported.
Provide a password file without putting its contents in argv or logs:

```sh
build/tools/sdfs-mount --password-file /private/sdfs-password --check SDOS_DATA.sdfs.img
SDFS_PASSWORD_FILE=/private/sdfs-password build/tools/sdfs-mount -f SDOS_DATA.sdfs.img /tmp/sdfs-data
```

`SDFS_PASSWORD` from a protected environment is also supported. Use exactly
one input, containing 1..1024 bytes; file inputs strip a single final LF/CRLF
and reject symlinks and special files. The tool has no password-value argument,
never prints password bytes, and never tries a default password.
Bootable SDOS packaging uses a narrower policy: 8..127 printable ASCII characters
to match the kernel unlock prompt and OOBE; generic FUSE unlock is not restricted.
The builder's literal `KRNL_DEFAULTPASS` is an insecure public provisioning credential only;
to inspect such an image, provide it explicitly in the private file/environment.
Password-only rekey does not rotate the data-encryption key. A holder of the
original factory image can recover that key and decrypt later data even after
password changes. Clones also share the same data key until an explicit v2
`RESET_DAK` completes. Before private use, either freshly format with a custom
private `SDFS_PASSWORD_FILE` or complete an independent v2 reset for each clone.
Public-default or pending-reset factory images are provisioning artifacts only.
Current v2 EZBOOT/OOBE instead completes `RESET_DAK` before account creation or
login; see the [key-reset integration note](../../research/sdfs-compact-key-reset-2026-12-03.md).
That replacement does not promise secure erasure of flash remnants or snapshots,
and it does not provide anti-rollback protection.
Wrong passwords or authenticated-data tampering fail closed with no plaintext
fallback. Source images remain read-only, including on unlock failure.

## Pending journal

A dirty journal normally reports `SDFS -16: journal replay required`. To inspect
the recoverable state without altering evidence:

```sh
build/tools/sdfs-mount --recover-copy -f SDOS_DATA.sdfs.img /tmp/sdfs-data
```

This copies the selected volume into a mode-0600 temporary file under `$TMPDIR`
(or `/tmp`), immediately unlinks its name, replays/reclaims **only that copy**
using real `fsync` barriers, then remounts the copy read-only. Sufficient temporary
disk space for the entire volume is required; the copy is streamed, not loaded
into RAM. It is discarded on exit. There is deliberately no write-back option.
Bad journal checksums, malformed metadata, unsupported features and invalid
ownership graphs fail closed even with recovery enabled. This is not a repair
or salvage utility. Hash the source before/after if preserving evidence matters.
For encrypted images the private copy remains encrypted on disk. Replay writes
use OS `getrandom` for fresh record material and real `fsync` barriers; an RNG
or flush error aborts recovery. It is then reopened through a read-only wrapper.
The authenticated logical superblock's UUID and label must match the envelope
before explicit encrypted recovery or filesystem journal replay can write the
copy. Opening an envelope itself performs no writes. A committed v2 encrypted
redo record is available as a read-only logical overlay, so it can be inspected
without `--recover-copy` when the filesystem journal is already clean.

## Pending DAK rotation

An interrupted v2 `RESET_DAK` is opened using the new password and both retained
keys. FUSE reports the pending rotation and reads the mixed-key filesystem;
it never starts, resumes, or finishes rotation, including with `--recover-copy`.
Explicit encrypted journal recovery may run on the private copy, but durable
rotation progress is not advanced. Logical writes remain blocked while rotation
is pending. If a filesystem journal also requires writes, inspection may still
return `SDFS_NEEDS_REPLAY`; resume rotation explicitly in SDOS rather than
expecting this diagnostic tool to rotate keys automatically.

## Semantics and limitations

- Always `ro,nodev,nosuid,noexec`, one FUSE dispatcher thread, no `allow_other`.
  File modes are 0444, directories 0555, owned by the mounting host account.
- Lists physical SDFS names/content, including `__sdos_vol__`. It does **not**
  apply SDOS users/ACLs or interpret SDOS virtual symlinks. Keep the image and
  mount private because this diagnostic view can expose user database data.
- 64-bit offsets/sizes are preserved. Linux's signed `off_t` cannot represent
  SDFS lengths above `INT64_MAX`; those return `EOVERFLOW`, never truncate.
  Linux FUSE limits a component to 255 bytes; longer SDFS names report
  `ENAMETOOLONG` rather than being renamed or truncated.
- Recognizes the kernel's 8-byte civil-time `mtime`, `atime`, and `ctime`
  attributes using the host timezone. Other attribute formats are ignored.
  SDOS `ctime` is creation time; POSIX `st_ctime` here is only its diagnostic
  projection, not a claim that SDFS tracks POSIX inode-change time.
- Space totals use the allocation bitmap. Per-file allocated-block counts and
  free inode counts are not exposed by the engine, so `st_blocks`/inode totals
  are zero (unknown); file byte lengths and volume free space remain accurate.
- Source image content, size, mtime and ctime are not written. `O_NOATIME` is
  attempted; host atime may change if the host denies that flag. Advisory shared
  locking plus source metadata checks detect cooperative/conventional writers,
  but are not a security guarantee against a malicious concurrent writer.
- Mount validates referenced pages, so large used volumes can take time.
  Password derivation also intentionally takes time. Unsupported algorithms and
  malformed envelopes are rejected. Encryption is experimental, has no
  anti-rollback guarantee, and does not make no-journal writes crash-atomic.

## Tests

```sh
sh tests/sdfs_fuse_test.sh
# Optional real exported image, always read-only:
SDFS_TEST_IMAGE=/absolute/path/SDOS_DATA.sdfs.img sh tests/sdfs_fuse_test.sh
```

Tests create disposable ordinary images, check listing/read/stat (including a
sparse >4 GiB file), timestamps, write refusal, corruption refusal, private-copy
journal recovery and source SHA-256 preservation, including encrypted replay.
The eight journal/compression/encryption combinations are built and checked;
if `/dev/fuse` is usable, each is mounted for file readback and write refusal.
Host helper tests inject entropy failures and short reads under 32/64-bit
ASan/UBSan, and verify password input bounds and default behavior.
No physical disks are opened.

For a reproducible capacity report, use the read-only shared-engine auditor:

```sh
SDFS_PASSWORD_FILE=/private/sdfs-password python3 tools/sdfs_mount/capacity.py os.img \
  --start 1050624 --sectors 262144 --staging dist/x86_64/filesystem
```

Use the actual partition geometry, not these example values. The JSON report
includes bitmap-allocated/free bytes, actual file byte totals and largest files,
current staging differences, and a before/after source SHA-256 check. Allocated
bytes include filesystem metadata and block rounding; file lengths are not an
allocation estimate, especially with compression or sparse files. Staging is
read-only; generated comparison metadata lives in a temporary directory.
On a slow Windows/WSL file bridge, `--metadata-only` skips full-image hashing
and reports that reduced verification explicitly; it checks source inode,
size, mtime and ctime but does not claim a content-hash comparison.

Verified in Debian WSL on 2026-12-03: 32/64-bit ASan/UBSan backend and host-helper
tests passed, followed by the final dual-slot CLI matrix with 13 real mounts.
All eight feature combinations read back correctly; encrypted private recovery,
password/tamper rejection and source SHA-256 preservation passed.

The FUSE callback signatures/build flags follow the upstream
[libfuse example](https://github.com/libfuse/libfuse/blob/master/example/hello.c).
