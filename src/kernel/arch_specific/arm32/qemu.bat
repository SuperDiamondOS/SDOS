@echo off
setlocal EnableExtensions
for %%I in ("%~dp0..\..\..\..") do set "ROOT=%%~fI"
if not defined BOARD set "BOARD=virt"
if not "%BOARD%"=="virt" if not "%BOARD%"=="rpi1b+" (echo Unsupported BOARD: %BOARD% & exit /b 1)
if not defined RAM set "RAM=512M"
if not defined AUDIO_DRIVER set "AUDIO_DRIVER=dsound"
if defined SDOS_QEMU_EXE (
    set "QEMU_EXE=%SDOS_QEMU_EXE%"
) else if exist "D:\Programs\Qemu\Main\qemu\qemu-system-arm.exe" (
    set "QEMU_EXE=D:\Programs\Qemu\Main\qemu\qemu-system-arm.exe"
) else (
    set "QEMU_EXE=qemu-system-arm.exe"
)
set "OUTPUT=%ROOT%\dist\arm32\%BOARD%"
set "KERNEL=%OUTPUT%\bootldr\virt\kernel.elf"
set "DISK=%OUTPUT%\os.img"
if "%BOARD%"=="rpi1b+" goto rpi
if not exist "%KERNEL%" goto missing
if not exist "%DISK%" goto missing
echo SDOS ARM32: QEMU virt, virtio GPU, keyboard, absolute mouse and FAT32 disk.
"%QEMU_EXE%" -M virt,highmem=off -cpu cortex-a15 -m %RAM% -serial none -kernel "%KERNEL%" -global virtio-mmio.force-legacy=false -device virtio-gpu-device -device virtio-keyboard-device -device virtio-tablet-device -netdev user,id=net0 -device virtio-net-device,netdev=net0 -audiodev "%AUDIO_DRIVER%,id=sound0" -device virtio-sound-device,audiodev=sound0 -drive "if=none,id=sdos,format=raw,file=%DISK%" -device virtio-blk-device,drive=sdos
exit /b %errorlevel%
:rpi
set "KERNEL=%OUTPUT%\bootldr\rpi1\kernel.uimg"
if not exist "%KERNEL%" goto missing
if not exist "%DISK%" goto missing
if not exist "%OUTPUT%\filesystem\SDOS\KERNEL.ELF" goto missing
if not defined QEMU_DISPLAY set "QEMU_DISPLAY=gtk"
if not defined QEMU_MONITOR set "QEMU_MONITOR=none"
if not defined QEMU_SNAPSHOT set "QEMU_SNAPSHOT=1"
if not "%QEMU_SNAPSHOT%"=="0" if not "%QEMU_SNAPSHOT%"=="1" (
    echo QEMU_SNAPSHOT must be 0 or 1.
    exit /b 1
)
set "SNAPSHOT_ARG="
if "%QEMU_SNAPSHOT%"=="1" set "SNAPSHOT_ARG=-snapshot"
set "PAUSE_ARG="
if "%QEMU_START_PAUSED%"=="1" set "PAUSE_ARG=-S"
echo SDOS Pi 1 B+ target: testing with QEMU raspi1ap, BCM2835 and 512 MiB RAM.
echo QEMU does not provide an exact B+ model. No physical SD card is used.
echo USB keyboard and mouse are connected through an emulated USB hub.
echo Click the graphics window to type. Serial input is disabled.
if "%QEMU_SNAPSHOT%"=="1" echo Temporary disk writes: discarded when QEMU exits. Set QEMU_SNAPSHOT=0 to keep writes.
"%QEMU_EXE%" -M raspi1ap -m 512M -name "SDOS Pi 1 test" -display "%QEMU_DISPLAY%" -monitor "%QEMU_MONITOR%" -kernel "%KERNEL%" -initrd "%OUTPUT%\filesystem\SDOS\KERNEL.ELF" -drive "if=sd,format=raw,file=%DISK%" -device usb-hub,id=sdoshub,port=1 -device usb-kbd,id=sdoskbd,port=1.1 -device usb-mouse,id=sdosmouse,port=1.2 -serial none %SNAPSHOT_ARG% %PAUSE_ARG%
exit /b %errorlevel%
:missing
echo Run ARCH=arm32 BOARD=%BOARD% ./build.sh and package.sh with --virt-img or --rpi-img from Debian WSL first.
exit /b 1
