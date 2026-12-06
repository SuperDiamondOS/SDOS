#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../../../.." && pwd)
qemu=${QEMU_SYSTEM:-qemu-system-arm}
board=${BOARD:-virt}
case "$board" in virt|rpi1b+) ;; *) echo "Unsupported BOARD: $board" >&2; exit 1 ;; esac
output="$root/dist/arm32/$board"
disk="$output/os.img"
if [ "$board" = 'rpi1b+' ]; then
    kernel="$output/bootldr/rpi1/kernel.uimg"
    [ -f "$kernel" ] && [ -f "$disk" ] && [ -f "$output/filesystem/SDOS/KERNEL.ELF" ] || {
        echo 'Run ARCH=arm32 BOARD=rpi1b+ ./build.sh and ./package.sh --rpi-img with the same variables.' >&2; exit 1;
    }
    snapshot=${QEMU_SNAPSHOT:-1}
    case "$snapshot" in 0|1) ;; *) echo 'QEMU_SNAPSHOT must be 0 or 1.' >&2; exit 1 ;; esac
    echo 'SDOS Pi 1 B+ target: testing with QEMU raspi1ap, BCM2835 and 512 MiB RAM.'
    echo 'QEMU does not provide an exact B+ model. No physical SD card is used.'
    echo 'USB keyboard and mouse are connected through an emulated USB hub.'
    echo 'Click the graphics window to type. Serial input is disabled.'
    set -- -M raspi1ap -m 512M -name 'SDOS Pi 1 test' \
        -display "${QEMU_DISPLAY:-gtk}" -monitor "${QEMU_MONITOR:-none}" \
        -kernel "$kernel" -initrd "$output/filesystem/SDOS/KERNEL.ELF" \
        -drive "if=sd,format=raw,file=$disk" -serial none \
        -device usb-hub,id=sdoshub,port=1 \
        -device usb-kbd,id=sdoskbd,port=1.1 -device usb-mouse,id=sdosmouse,port=1.2
    if [ "$snapshot" = 1 ]; then
        echo 'Temporary disk writes: discarded when QEMU exits. Set QEMU_SNAPSHOT=0 to keep writes.'
        set -- "$@" -snapshot
    fi
    if [ "${QEMU_START_PAUSED:-0}" = 1 ]; then set -- "$@" -S; fi
    exec "$qemu" "$@"
fi
kernel="$output/bootldr/virt/kernel.elf"
if [ ! -f "$kernel" ] || [ ! -f "$disk" ]; then
    echo 'Run ARCH=arm32 ./build.sh and ARCH=arm32 ./package.sh --virt-img first.' >&2
    exit 1
fi
echo 'SDOS ARM32: QEMU virt, virtio GPU, keyboard, absolute mouse and FAT32 disk.'
exec "$qemu" -M virt,highmem=off -cpu cortex-a15 -m "${RAM:-512M}" \
    -serial none -kernel "$kernel" -global virtio-mmio.force-legacy=false \
    -device virtio-gpu-device -device virtio-keyboard-device -device virtio-tablet-device \
    -netdev user,id=net0 -device virtio-net-device,netdev=net0 \
    -audiodev "${AUDIO_DRIVER:-sdl},id=sound0" -device virtio-sound-device,audiodev=sound0 \
    -drive "if=none,id=sdos,format=raw,file=$disk" -device virtio-blk-device,drive=sdos
