#!/usr/bin/env sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
case "${1:-}" in
    rpi1b+|virt) ARCH=arm32; BOARD=$1; export ARCH BOARD ;;
esac
ARCH=${ARCH:-i686}
BOOT_MODE=${BOOT_MODE:-mbr}
STORAGE_MODE=${1:-usb}
QEMU_DISPLAY=${QEMU_DISPLAY:-gtk,gl=${QEMU_GL:-off},grab-on-hover=on}
RAM=${RAM:-4G}
ACCEL=${ACCEL:-tcg}
QEMU_GL=${QEMU_GL:-off}
AUDIO=${AUDIO:-sdl}
MONITORS=${MONITORS:-1}
case "$MONITORS" in
    1|2|3|4) ;;
    *) echo 'error: MONITORS must be 1, 2, 3 or 4' >&2; exit 1 ;;
esac

# efi64: a computer with a 64-bit UEFI, which starts the i686 system as well.
if [ "$BOOT_MODE" = efi64 ]; then
    QEMU_SYSTEM=${QEMU_SYSTEM:-qemu-system-x86_64}
fi
case "$ARCH" in
    i686) QEMU_SYSTEM=${QEMU_SYSTEM:-qemu-system-i386} ;;
    x86_64) QEMU_SYSTEM=${QEMU_SYSTEM:-qemu-system-x86_64}
        if [ "$BOOT_MODE" = efi ]; then BOOT_MODE=efi64; fi ;;
    arm32) exec sh "$SCRIPT_DIR/src/kernel/arch_specific/arm32/qemu.sh" ;;
    *) echo "error: unsupported ARCH '$ARCH' (supported: i686, x86_64, arm32)" >&2; exit 1 ;;
esac
if [ "$ARCH" = x86_64 ] && [ "$ACCEL" = tcg ]; then
    CPU=${CPU:-max}
fi
if [ "$ARCH" = x86_64 ]; then
    AUDIO_DEVICE=${AUDIO_DEVICE:-hda}
else
    AUDIO_DEVICE=${AUDIO_DEVICE:-sb16}
fi
case "$AUDIO_DEVICE" in
    hda|sb16) ;;
    *) echo 'error: AUDIO_DEVICE must be hda or sb16' >&2; exit 1 ;;
esac
# IMAGE=path boots another image, for example one of a TOOLCHAIN=gnu build.
case "$BOOT_MODE" in
    mbr|efi64) IMAGE_PATH=${IMAGE:-$SCRIPT_DIR/dist/$ARCH/os.img} ;;
    efi) IMAGE_PATH=${IMAGE:-$SCRIPT_DIR/dist/$ARCH/os-efi.img} ;;
    *) echo "error: BOOT_MODE must be mbr, efi or efi64" >&2; exit 1 ;;
esac
case "$STORAGE_MODE" in
    usb|ide) ;;
    *) echo "Usage: ARCH=i686 BOOT_MODE=mbr|efi|efi64 ./qemu.sh [usb|ide]" >&2; exit 1 ;;
esac

if ! command -v "$QEMU_SYSTEM" >/dev/null 2>&1; then
    echo "error: $QEMU_SYSTEM is required but was not found in PATH" >&2
    echo "Install it in Debian WSL with: sudo apt install qemu-system-x86" >&2
    exit 1
fi
if [ ! -f "$IMAGE_PATH" ]; then
    if [ "$BOOT_MODE" = efi ]; then PACKAGE=efi; else PACKAGE=mbr; fi
    echo "Image not found at $IMAGE_PATH" >&2
    echo "Run ARCH=$ARCH ./build.sh && ARCH=$ARCH ./package.sh --$PACKAGE-img first." >&2
    exit 1
fi

set -- \
    -M "pc,accel=$ACCEL,i8042=on,usb=on,vmport=off" \
    -m "$RAM" \
    -display "$QEMU_DISPLAY" \
    -vga std \
    -audiodev "$AUDIO,id=sdosaudio" \
    -netdev user,id=sdnet0 \
    -device rtl8139,netdev=sdnet0
display_index=2
while [ "$display_index" -le "$MONITORS" ]; do
    set -- "$@" -device "secondary-vga,id=screen$display_index"
    display_index=$((display_index + 1))
done
if [ -n "${CPU:-}" ]; then
    set -- "$@" -cpu "$CPU"
fi
if [ "$AUDIO_DEVICE" = hda ]; then
    # Newer versions of QEMU do not have this property any more.
    HDA_TIMER=
    if "$QEMU_SYSTEM" -device hda-duplex,help 2>/dev/null | grep -q use-timer; then HDA_TIMER=,use-timer=off; fi
    set -- "$@" -device intel-hda -device "hda-duplex,audiodev=sdosaudio$HDA_TIMER"
else
    set -- "$@" -device sb16,audiodev=sdosaudio
fi

if [ "$BOOT_MODE" != mbr ]; then
    EFI_FIRMWARE=${EFI_FIRMWARE:-}
    EFI_VARS_TEMPLATE=${EFI_VARS_TEMPLATE:-}
    if [ -z "$EFI_FIRMWARE" ]; then
        if [ "$BOOT_MODE" = efi64 ]; then
            set_firmware='/usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/OVMF/OVMF_CODE.fd'
        else
            set_firmware='/usr/share/ovmf-ia32/OVMF_CODE_4M.fd /usr/share/ovmf-ia32/OVMF.fd /usr/share/qemu/edk2-i386-code.fd'
        fi
        for candidate in $set_firmware; do
            if [ -f "$candidate" ]; then
                EFI_FIRMWARE=$candidate
                break
            fi
        done
    fi
    if [ -z "$EFI_VARS_TEMPLATE" ] && [ -n "$EFI_FIRMWARE" ]; then
        case "$EFI_FIRMWARE" in
            */OVMF_CODE_4M.fd) EFI_VARS_TEMPLATE=${EFI_FIRMWARE%/*}/OVMF_VARS_4M.fd ;;
            */OVMF_CODE.fd|*/OVMF.fd) EFI_VARS_TEMPLATE=${EFI_FIRMWARE%/*}/OVMF_VARS.fd ;;
            */edk2-i386-code.fd) EFI_VARS_TEMPLATE=${EFI_FIRMWARE%/*}/edk2-i386-vars.fd ;;
        esac
    fi
    if [ -z "$EFI_FIRMWARE" ] || [ ! -f "$EFI_FIRMWARE" ] || \
       [ -z "$EFI_VARS_TEMPLATE" ] || [ ! -f "$EFI_VARS_TEMPLATE" ]; then
        if [ "$BOOT_MODE" = efi64 ]; then EFI_PACKAGE=ovmf; else EFI_PACKAGE=ovmf-ia32; fi
        echo "error: UEFI firmware was not found." >&2
        echo "Install it with: sudo apt install $EFI_PACKAGE" >&2
        echo "Or set EFI_FIRMWARE and EFI_VARS_TEMPLATE to its pflash files." >&2
        exit 1
    fi
    EFI_VARS="$SCRIPT_DIR/build/obj/$ARCH/$BOOT_MODE-vars.fd"
    mkdir -p "${EFI_VARS%/*}"
    if [ ! -f "$EFI_VARS" ] || [ "$EFI_VARS_TEMPLATE" -nt "$EFI_VARS" ]; then
        cp "$EFI_VARS_TEMPLATE" "$EFI_VARS"
    fi
    set -- "$@" \
        -drive "if=pflash,format=raw,unit=0,readonly=on,file=$EFI_FIRMWARE" \
        -drive "if=pflash,format=raw,unit=1,file=$EFI_VARS"
fi

if [ "$STORAGE_MODE" = usb ]; then
    set -- "$@" \
        -drive "if=none,id=sdosusb,media=disk,format=raw,file=$IMAGE_PATH" \
        -device qemu-xhci,id=sdxhci \
        -device usb-storage,bus=sdxhci.0,drive=sdosusb,bootindex=1 \
        -boot order=c,menu=off
else
    set -- "$@" \
        -drive "if=ide,index=0,media=disk,format=raw,file=$IMAGE_PATH" \
        -boot c
fi

echo "Booting SDOS..."
echo "  Architecture: $ARCH  Firmware: $BOOT_MODE  Storage: $STORAGE_MODE"
echo "  Image: $IMAGE_PATH"
echo "  RAM: $RAM  Accelerator: $ACCEL  Host OpenGL: $QEMU_GL  Audio: $AUDIO"
echo "  CPU: ${CPU:-QEMU default}"
exec "$QEMU_SYSTEM" "$@"
