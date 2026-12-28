# Optional Source Expansions

Each subdirectory is a selectable overlay. Nothing here is enabled by default.
Run the build/package scripts from Linux or Debian WSL as before.

```sh
export EXPANSIONS='router_boot;router_utils'
ARCH=x86_64 ./build.sh
ARCH=x86_64 ./package.sh --mbr-img
```

The quotes around the semicolon-separated list are required by the shell.
Later expansions override earlier ones, on top of the base `src/` tree.
An expansion contains any of these paths directly (not another `src/` wrapper):

```text
src_expansions/router_utils/
  files/SDOS/TERM/NETWORK/ROUTER.BIN/build.conf
  files/SDOS/TERM/NETWORK/ROUTER.BIN/router.c
  static_files/SDOS/CONFIG/ROUTER.INI
  bootldr/
  kernel/arch_specific/
  runtime/
  build/
  vendor/
  build.sh
  delete_list.txt
```

`vendor/<name>/` is a vendor folder that only this expansion needs, with its recipe
in `vendor/<name>/build/recipe.py`. It appears beside the project's own vendor
folders while the expansion is selected; its name must not exist there already.
`build.sh` builds just the expansion (`./build.sh --expansion-only` with EXPANSIONS
set) into `dist/<target>/expansions/<name>/filesystem`, with the same cache as a full
build. See `cpython`, `openjdk` and `lwjgl`, which becomes a part of `openjdk`.
`mclaunch`, a Minecraft launcher, needs all three:
`EXPANSIONS='cpython;openjdk;lwjgl;mclaunch'`.
`linux` runs unchanged Linux programs (x86_64 only), see its README.
`steam_UNOFFICIAL` starts Valve's Steam client with it.

`tools/` holds helpers to run by hand; the build does not look at it.

`deletion_list.txt` is also accepted. Lists from the base and all expansions
are combined, not overwritten. Paths refer to the logical filesystem staging
tree, before `/home` and `/programs` are routed to the data partition. A leading
slash is optional. Files and whole directories can be removed; blank lines and
`#` comments are ignored. Matching is case-insensitive like FAT. Wildcards,
traversal, drive letters, ambiguous case matches, and symlink escapes fail safely.
Deletion applies after all build outputs, static files, and licenses are staged.
It deliberately can remove files you manually added under the named staged path.

Merged sources are cached in `build/source_views/`; the original source tree is
not edited. Normal build artifacts and vendor caches remain in their usual
locations. Expansions contain trusted code and build scripts, not sandboxed data.
Do not run expansions from untrusted sources. Switching the selected expansions
requires a full build (not `--kernel-only`). An empty `EXPANSIONS=''` selects base
sources again. Previously build-managed files are pruned; user-added media stays.

The successful build records its selection and deletion list in
`dist/<target>/build-selection.json`. Packaging uses that selection if EXPANSIONS
is unset, and rejects an explicitly different selection until you rebuild.

## Build-Only Outputs

Use `files/noinclude/.../SOMETHING.BIN/` or `.LIB/` for build-only units, and
`static_files/noinclude/` for build-only static files. They appear in the generated
`filesystem/noinclude/` tree but no MBR, EFI, virt, or Pi image includes that tree.
The name is recognized case-insensitively at the filesystem root only.

## Vendor Recipes And Boot Profiles

Vendor-owned recipes live in `vendor/<name>/build/recipe.py` and implement
`prepare(builder) -> (compiler_flags, link_inputs)`. Their helper scripts/configs
live beside them, such as `vendor/ffmpeg/build/arm/`. Units select them with the
existing `SDOS_VENDOR` setting and declare license dependencies in `vendorcfg.json`.
Reusable compiler/toolchain setup stays in `src/build/toolchain/`.

Each bootloader owns a `package.json` under `src/bootldr/`. This describes required
artifacts, boot files, output filename, optional MBR payload, and image-capacity
rounding. `src/build/volume_layout.py` handles generic FAT volumes and disk layout,
not board-specific firmware names. Expansions can override these profiles too.

## Raspberry Pi Firmware

```sh
ARCH=arm32 BOARD=rpi1b+ ./build.sh  # default pinned firmware
PI_FIRMWARE_VERSION='<upstream tag or full commit>' ARCH=arm32 BOARD=rpi1b+ ./build.sh
PI_FIRMWARE_PATH='/path/to/firmware/boot' ARCH=arm32 BOARD=rpi1b+ ./build.sh
ARCH=arm32 BOARD=rpi1b+ ./package.sh --rpi-img
```

Custom paths take precedence over the version variable. Supply `bootcode.bin`,
`start.elf`, `fixup.dat`, `bcm2708-rpi-b-plus.dtb`, `LICENCE.broadcom`, and
`COPYING.linux`; a firmware checkout with a `boot/` child is accepted too.
The SDOS loader remains `kernel.img`: upstream Linux kernel images are not copied.
Non-default versions resolve once to an immutable upstream commit. Downloads are
cached and SHA256-locked under `build/vendor/rpi-firmware/`. The default retains
the checked-in SHA256 pins; a newly selected version trusts the first HTTPS fetch,
then checks cached bytes against the recorded hashes. Custom bundles are copied
into a content-addressed snapshot. Selection and hashes are staged as
`bootldr/rpi1/firmware.json`; packaging uses those staged files without downloading.
The selected firmware's notices are included when LICENSES is enabled.

Firmware source: https://github.com/raspberrypi/firmware
