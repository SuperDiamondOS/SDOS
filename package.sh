#!/usr/bin/env sh
set -eu
export PYTHONDONTWRITEBYTECODE=1

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
if [ "${SDOS_SOURCE_VIEW_ACTIVE:-0}" != 1 ]; then
    exec python3 "$SCRIPT_DIR/src/build/source_tree.py" package "$@"
fi
SOURCE_DIR=${SDOS_SOURCE_ROOT:-$SCRIPT_DIR/src}
ARCH=${ARCH:-i686}
case "$ARCH" in
    i686|x86_64|arm32) ;;
    *) echo "error: unsupported ARCH '$ARCH' (supported: i686, x86_64, arm32)" >&2; exit 1 ;;
esac
# Same rule as src/build/build_paths.py: TOOLCHAIN=gnu builds use build_gnu,
# and any cache other than "build" stages into <BUILD_CACHE>/dist/<arch>.
TOOLCHAIN=${TOOLCHAIN:-${SDOS_TOOLCHAIN:-sdc}}
if [ -n "${BUILD_CACHE:-}" ]; then BUILD_ROOT=$BUILD_CACHE
elif [ "$TOOLCHAIN" = gnu ]; then BUILD_ROOT=build_gnu
else BUILD_ROOT=build; fi
if [ "$BUILD_ROOT" = build ]; then
    DIST_DIR="$SCRIPT_DIR/dist/$ARCH"
else
    case "$BUILD_ROOT" in /*) ;; *) BUILD_ROOT="$SCRIPT_DIR/$BUILD_ROOT" ;; esac
    DIST_DIR="$BUILD_ROOT/dist/$ARCH"
fi
if [ "$ARCH" = arm32 ]; then
    BOARD=${BOARD:-virt}
    case "$BOARD" in virt|rpi1b+) ;; *) echo "error: unsupported ARM BOARD '$BOARD'" >&2; exit 1 ;; esac
    DIST_DIR="$DIST_DIR/$BOARD"
fi

usage() {
    echo "Usage: ./package.sh --mbr-img | --efi-img | --installer-img | --virt-img | --rpi-img"
    echo ""
    echo "  --mbr-img  Package a disk image for BIOS and 64-bit UEFI computers."
    echo "  --efi-img  Package a disk image for UEFI only (i686)."
    echo "  --installer-img Package a medium that installs SDOS on a disk; same as ./package_installer.sh."
    echo "                  MEDIA_TYPE=img (default, for a USB stick) or iso (for a CD, DVD or USB stick)."
    echo "  --virt-img Package an ARM32 virt disk (kernel loaded by QEMU)."
    echo "  --rpi-img  Package an ARM32 Raspberry Pi 1 B+ SD-card image."
    echo ""
    echo "SDOS_SYS is always FAT32. SDOS_DATA_FS=fat32|sdfs selects the data filesystem."
    echo "Default: fat32. SDFS is experimental and uses MBR partition type 0x7F."
    echo "SDOS_FS_SIZE_MB and SDOS_DATA_SIZE_MB set their sizes (default: 64 each)."
    echo "SDFS_JOURNAL=0|1 controls the SDFS journal (default: 1)."
    echo "Journaled SDFS requires a disk driver with real flush barriers for writable use."
    echo "SDFS_COMPRESSION=none|rle and SDFS_ENCRYPTION=none|aes256-gcm (defaults: none)."
    echo "Other compression/encryption values are rejected, not silently ignored."
    echo "SDFS_PASSWORD or SDFS_PASSWORD_FILE supplies encryption credentials, never a password argument."
    echo "Bootable SDOS passwords require 8..127 printable ASCII characters (after file LF/CRLF removal)."
    echo "Without either, a PUBLIC provisioning password is used: NOT confidential storage."
    echo "Password rekey does not rotate the data key: factory-image holders can decrypt later data."
    echo "Clones share the data key; use a private SDFS_PASSWORD_FILE at fresh format for confidentiality."
    echo "Compression/encryption require SDOS_DATA_FS=sdfs; SYS stays FAT32."
    echo "SDFS packaging needs a native C compiler: HOST_CC (default: cc)."
    echo "Images remain subject to disk capacity, MBR geometry, and current OS/API limits."
}

case "${1:-}" in
    --virt-img)
        [ "$#" -eq 1 ] && [ "$ARCH" = arm32 ] && [ "$BOARD" = virt ] || { usage >&2; exit 1; }
        PACKAGE_MODE=virt ;;
    --rpi-img)
        [ "$#" -eq 1 ] && [ "$ARCH" = arm32 ] && [ "$BOARD" = rpi1b+ ] || { usage >&2; exit 1; }
        PACKAGE_MODE=rpi ;;
    --mbr-img)
        [ "$#" -eq 1 ] || { usage >&2; exit 1; }
        PACKAGE_MODE=mbr ;;
    --installer-img)
        [ "$#" -eq 1 ] && [ "$ARCH" != arm32 ] || { usage >&2; exit 1; }
        PACKAGE_MODE=installer ;;
    --efi-img)
        if [ "$ARCH" = x86_64 ]; then echo 'error: for x86_64 use --mbr-img: that image starts on UEFI computers too' >&2; exit 1; fi
        [ "$#" -eq 1 ] || { usage >&2; exit 1; }
        PACKAGE_MODE=efi ;;
    -h|--help) usage; exit 0 ;;
    *) usage >&2; exit 1 ;;
esac
if [ "$ARCH" = arm32 ] && [ "$PACKAGE_MODE" != virt ] && [ "$PACKAGE_MODE" != rpi ]; then
    echo 'error: ARM32 uses --virt-img or --rpi-img, not an x86 bootloader.' >&2; exit 1
fi

for tool in python3 mkfs.fat mcopy mmd; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "error: $tool is required but was not found in PATH" >&2
        exit 1
    fi
done

# The medium of the installer has only a system volume, of the size that it needs.
if [ "$PACKAGE_MODE" = installer ]; then
    python3 "$SOURCE_DIR/build/installer_image.py" --dist "$DIST_DIR" --check
    python3 "$SOURCE_DIR/build/licenses.py" --arch "$ARCH"
    exec python3 "$SOURCE_DIR/build/installer_image.py" --dist "$DIST_DIR"
fi

# Check inputs before refreshing notices or creating any image.
set -- --dist "$DIST_DIR" --mode "$PACKAGE_MODE" \
    --system-size-mb "${SDOS_FS_SIZE_MB:-64}" --data-size-mb "${SDOS_DATA_SIZE_MB:-64}"
python3 "$SOURCE_DIR/build/volume_layout.py" "$@" --check

# Refresh only manifest-owned notices, never compile or relocate staged files.
# LICENSES=0 is only for private test images, not notice-free redistribution.
if [ "$ARCH" = arm32 ]; then
    python3 "$SOURCE_DIR/build/licenses.py" --arch "$ARCH" --board "$BOARD"
else
    python3 "$SOURCE_DIR/build/licenses.py" --arch "$ARCH"
fi

# The helper works only with regular temporary files under dist and atomically
# replaces the selected image after both volumes and all boot files are ready.
python3 "$SOURCE_DIR/build/volume_layout.py" "$@"
