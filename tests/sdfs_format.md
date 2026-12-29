# Experimental SDFS v1 disk format

This document and `src/kernel/core/sdfs/sdfs.h` are the formatter contract.
Use the shared engine's `sdfs_format`/`sdfs_mount`/file APIs to construct images;
do not independently serialize internal metadata. No kernel dependencies.

## Geometry and integrity

All offsets are relative to the partition. Sector size is 512 bytes, page size
4096 bytes. Multibyte fixed fields are little-endian. Every typed page has an
IEEE CRC32 at byte 4092 covering bytes 0..4091. Reserved bytes are zero.
The immutable superblock is page 0, beginning `SDFS\r\n\x1a\n`, NOT FAT.

Superblock fields: version u32 at 8, page size u32 at 12, feature flags u32 at
16, compression u32 at 20, encryption u32 at 24, reserved u32 at 28; total
pages u64 at 32, bitmap start u64 at 40, bitmap page count u64 at 48, root
inode page u64 at 56, control page u64 at 64; UUID 16 bytes at 72; at 88 a
canonical ULEB128 label length followed by UTF-8 label bytes (maximum 255).
Total pages is floor(volume sectors / 8). Unused trailing sectors are ignored.
Version 1 accepts only feature bit 0 (redo journal), compression 0 (none) or
1 (SDFS bounded RLE extents), and encryption 0 (none). Other settings are
rejected, never silently ignored. See `sdfs_compression.md` for the `SDR1`
extent format and codec contract. Encryption belongs to the outer `SdfsIo`
envelope, not an inner encryption flag.

With journaling: page 1 contains the commit sector, pages 2..33 contain at most
32 complete redo page images. Bitmap starts at 34. Without journaling bitmap
starts at 1. Bitmap page count is ceil(total pages / 16384). Root is immediately
after bitmaps, control page follows root. Everything through control is reserved.
Each bitmap page: `SDBM` at 0, bitmap index u64 at 8, 2048 allocation-map bytes
at 32 (least significant bit first). Bits outside the volume must be set.
Root is dynamically structured like other directory inodes, but cannot be
removed or renamed. Control: `SDCT` at 0, orphan-list head u64 at 8.

## Inodes, names, attributes and content

No preallocated inode table: each inode is allocated from the ordinary free
page bitmap. An inode page has `SDIN` at 0 and canonical ULEB128 fields at 8,
in order: type, parent, previous sibling, next sibling, first child,
first attribute, name byte length, name-chain head, content byte length,
content-chain head, content-chain tail, next orphan. Types: file 1, directory
2, attribute 3. Pointers are page numbers; zero means absent. Directory and
attribute lists are doubly linked. Attribute names are arbitrary nonempty
NUL-free byte strings, not a hardcoded schema. Values are arbitrary bytes.
Path components are case-sensitive NUL-free names excluding `/`, `.` and `..`.
API paths start at `/`; `.` and `..` are normalized by traversal.

Names and content use `SDDA` pages: next pointer u64 at 8, logical payload-page
index u64 at 16, payload at 32, payload size 4032 bytes. Contents are ordered by
strictly increasing logical index; holes read as zero. Names are contiguous
non-sparse chains. CRC32 covers payload as well as pointers. File sizes and
logical indexes are 64-bit, with overflow checks; the format has no FAT 4 GiB
limit and no fixed inode count. Finite disks, available memory and host/kernel
API widths remain practical limits. This is not a claim of infinite resources.
Compression-1 volumes can additionally use `SDR1` pages covering two to four
logical pages each; ordered intervals must not overlap. Raw and compressed
pages coexist, and both names and content use the same extent reader.

## Transactions and reclamation

Journal commit sector (512 bytes at sector 8): magic `SDJCOM1\0`, sequence u64
at 8, entry count u32 at 16, zero u32 at 20; entries starting at 24 each contain
target page u64 and CRC32 of all 4096 redo-image bytes u32. CRC32 at byte 508
covers bytes 0..507. Clean magic `SDJCLEAN`, count zero. Targets must be unique
mutable metadata/data pages (bitmap start onward); the superblock/journal are
never valid targets. Invalid commit checksums fail closed. Replay validates
ALL images before writing ANY target.

Commit ordering: pages that were free before the transaction, to their places
(nothing refers to them yet; only if the transaction frees no page); redo images
of the others, flush; committed header, flush; home images,
flush; clean header, flush. Assumes the driver supplies actual stable-media
barriers. A readback is not a barrier. Missing flush makes journal mounts
read-only, and pending replay returns NEEDS_REPLAY. Journal format without
flush is rejected. The engine reports journal_durable separately. Hardware
lying about flush/atomicity cannot be repaired by this format.

With sdfs_hold() several finished calls share one transaction; a power cut then
drops the last calls, in order. A step that frees pages ends the transaction.

An error during commit faults the mount; caller must remount. Long appended data
goes directly to free pages, up to 65536 of them in one transaction with the
bitmap, inode and previous last page. Large writes
are multiple bounded transactions and may return a committed partial length.
Non-journal writes are not crash-atomic and require offline checking after
unclean power loss. In-memory calls are serialized; callbacks must not reenter.

Unlinked and staging objects live on the durable control-page orphan list.
Reclamation frees name/content pages and attributes incrementally, then the
inode. Interrupted reclamation resumes at writable mount. Rename and attribute
replacement swap references atomically before freeing old storage. Deleted or
overwritten blocks return to the allocator, not an ever-growing append log.

## Host formatter integration

Provide pread/pwrite callbacks accepting a u64 sector and a u32 count, malloc/
free callbacks, and fsync as flush. Return 0 for successful complete I/O, a
negative value for any short/error I/O. Pass an explicit generated UUID, volume
label `SDOS_DATA`, and requested journal bit. Fill using mkdir/create/write/
setattr; close with sync/unmount. Treat any error as a failed image build.
System volume remains FAT32; experimental SDFS DATA partition type is 0x7f.

## Validation and current limits

`sh tests/sdfs_engine_test.sh` runs the same engine under 32-bit and 64-bit
ASan/UBSan, then checks freestanding objects have no undefined runtime symbols.
It covers 270 dynamically allocated files, 6000-byte names, arbitrary binary
attributes with 5000-byte names, sparse 6 GiB and UINT64_MAX logical lengths,
short buffers, read-only media, out-of-space recovery, and block reclamation.
For each architecture 906 injected write/flush failure points exercise failed,
completed-but-reported-failed and torn writes with a volatile/stable disk model.
Corruption tests cover checksums, journal images, malformed ULEB128, cycles,
out-of-range pointers, cross-linked data, unreachable allocations and allocation
failures. Only private RAM images are touched.

Mount currently audits every referenced data page and the allocation bitmap;
this prioritizes fail-closed integrity over fast mounting of large used volumes.
Directory lookup is linear. Overwriting commits as many payload pages (compression 1:
aligned four-page windows) per transaction as fit into the 32 journal images;
large requests are not whole-request atomic. Sparse files do not consume disk
for holes. Callers must serialize access to a mount; the BUSY guard detects
reentry but is not a multicore lock. No mounted-media mutation by another OS is
supported. Mount is fail-closed, not a repairing fsck. Inner encryption,
storage authentication, online repair and non-journal power-loss recovery are
not implemented here. The CRC protects against accidental damage, not attackers.
