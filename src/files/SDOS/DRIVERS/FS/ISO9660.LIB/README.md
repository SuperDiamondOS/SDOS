# ISO9660 read-only filesystem

Real loadable code, shared by i686, x86_64 and ARM32. `storage_fs_driver()`
implements the shared StorageFsDriver ABI; `iso9660_driver()` also exposes the
standalone parser for tests. The runtime mount dispatcher owns mount paths,
permissions and duplicate volume-label handling.

Supports primary volume descriptors, labels, directories, case-insensitive
ISO names (strips `;version`), normalized paths, empty files, and byte-offset
read areas. Reads validate both-endian sizes/addresses, directory record bounds,
volume/extent bounds and source capacity. Read failures never publish a mount.

Only 2048-byte logical ISO blocks and single-volume, non-interleaved,
single-extent files are supported. Joliet, Rock Ridge, UDF, symlinks and writes
are not implemented. A disc with those extensions can still expose its primary
ISO9660 names, but extension metadata is not interpreted. Directories are capped
at 16 MiB and path depth at 32 to bound work on malformed media. One library
instance supports 32 mounted contexts. Serialize operations on each context.

Format reference: [ECMA-119](https://ecma-international.org/publications-and-standards/standards/ecma-119/).
Tests: `tests/optical_test.sh`, `tests/optical_guest_test.sh`,
`tests/optical_loader_test.sh`. All generated images stay under
`build/tests/optical/`; existing user ISOs and physical drives are not touched.
