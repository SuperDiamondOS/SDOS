# SDOS Source Layout

- `build/` contains the one build engine and architecture target descriptions.
- `kernel/core/` contains shared resident services and common boot policy.
- `kernel/arch_specific/{i686,x86_64,arm32}/` contains native entry points,
  linker layouts and platform backends. `arch_specific/x86/` holds hardware
  code shared by the two x86 targets.
- `bootldr/mbr/` contains the shared x86 BIOS MBR and BOOT2 loader.
- `bootldr/efi/i686/` contains the IA32 EFI loader. Other firmware targets
  can be added without duplicating the filesystem or package builder.
- `files/` contains buildable packages mirroring their installed paths.
- `static_files/` contains configuration, fonts, certificates, text, images
  and other files copied unchanged to every target filesystem.
- `runtime/` contains shared app entry stubs and vendor integration helpers.
- Third-party source stays in the repository-level `vendor/` directory.

A directory ending in `.BIN` builds an executable at that path; `.LIB`
builds a library. Source and ABI headers stay beside their owning package.
The common builder discovers `.c`, `.S` and `.asm` files recursively. A
package's `arch_specific/<arch>/` or `arch_specific/<family>/` sources are
included only for that target. The i686 linker script remains in its
package; native ELF targets share their architecture's module linker layout.

Packages declare supported targets in their local `build.conf`, for example:

```sh
SDOS_ARCHS="i686 x86_64 arm32"
```

No declaration defaults to i686, so unported code is not silently advertised
as compatible. Metadata also selects vendors, exports, aliases, linker
options and extra resident components. Adding a package does not require an
edit to `build.sh`. `KERNEXT.BIN/build.conf` marks the installed kernel path;
kernel source itself lives under `kernel/`, not inside an app package.

All targets use the same commands:

```sh
ARCH=i686 ./build.sh
ARCH=x86_64 ./build.sh
ARCH=arm32 ./build.sh
./build.sh --arch arm32 --plan
```

`build/obj/<arch>/` holds objects, symbols and SHA256 cache signatures.
`build/dist/<arch>/` holds completed package outputs. Vendor compilation
caches stay in `build/vendor/`, separated where the ABI differs. Rebuilding
one architecture cannot reuse another architecture's objects.

Final files go to `dist/<arch>/filesystem/` and loaders to
`dist/<arch>/bootldr/`. Packaging remains separate:

```sh
ARCH=i686 ./package.sh --mbr-img
ARCH=i686 ./package.sh --efi-img
ARCH=x86_64 ./package.sh --mbr-img
ARCH=arm32 ./package.sh --virt-img
```

The build does not format or flash a physical drive. User-added files in the
output filesystem are preserved. See `ARCHITECTURES.md` for supported APIs,
boot methods and current ARM limitations.
