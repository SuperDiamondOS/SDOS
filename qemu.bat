@echo off
setlocal EnableExtensions EnableDelayedExpansion

set "SCRIPT_DIR=%~dp0"
rem Board shortcuts also select ARM, even if ARCH was set for an earlier run.
if /I "%~1"=="rpi1b+" (
    set "ARCH=arm32"
    set "BOARD=rpi1b+"
)
if /I "%~1"=="virt" (
    set "ARCH=arm32"
    set "BOARD=virt"
)
if not defined ARCH set "ARCH=i686"
if /I "%ARCH%"=="arm32" (
    call "%SCRIPT_DIR%src\kernel\arch_specific\arm32\qemu.bat"
    exit /b !errorlevel!
)
if not defined BOOT_MODE set "BOOT_MODE=mbr"
set "STORAGE_MODE=%~1"
if not defined STORAGE_MODE (
    set "STORAGE_MODE=usb"
)
if not defined RAM set "RAM=4G"
if not defined ACCEL set "ACCEL=tcg"
set "CPU_ARGS="
rem CPU=max exposes emulated AMD-V for SDVM tests under QEMU TCG.
if not defined CPU if /I "%ARCH%"=="x86_64" if /I "%ACCEL%"=="tcg" set "CPU=max"
if defined CPU set "CPU_ARGS=-cpu %CPU%"
if not defined QEMU_GL set "QEMU_GL=off"
if not defined MONITORS set "MONITORS=1"
set "DISPLAY_ARGS="
set "VALID_MONITORS="
for %%n in (1 2 3 4) do if "%MONITORS%"=="%%n" set "VALID_MONITORS=1"
if not defined VALID_MONITORS (
    echo MONITORS must be 1, 2, 3 or 4.
    exit /b 1
)
for /L %%n in (2,1,%MONITORS%) do set "DISPLAY_ARGS=!DISPLAY_ARGS! -device secondary-vga,id=screen%%n"
if not defined AUDIO set "AUDIO=dsound"
if not defined AUDIO_DEVICE (
    if /I "%ARCH%"=="x86_64" (set "AUDIO_DEVICE=hda") else (set "AUDIO_DEVICE=sb16")
)
if /I "%AUDIO_DEVICE%"=="hda" (
    set "AUDIO_DEVICE_ARGS=-device intel-hda -device hda-duplex,audiodev=sdosaudio"
) else if /I "%AUDIO_DEVICE%"=="sb16" (
    set "AUDIO_DEVICE_ARGS=-device sb16,audiodev=sdosaudio"
) else (
    echo AUDIO_DEVICE must be hda or sb16.
    exit /b 1
)

set "IRQCHIP_ARG="
set "IRQCHIP_LABEL=default"
if defined IRQCHIP (
    set "IRQCHIP_ARG=,kernel-irqchip=!IRQCHIP!"
    set "IRQCHIP_LABEL=!IRQCHIP!"
)

if /I not "%ARCH%"=="i686" (
    if /I not "%ARCH%"=="x86_64" (
        echo Unsupported ARCH "%ARCH%". Supported: i686, x86_64.
        exit /b 1
    )
)
if /I "%ARCH%"=="x86_64" (
    if /I not "%BOOT_MODE%"=="mbr" (
        echo The x86_64 development port currently supports MBR boot only.
        exit /b 1
    )
)
if /I "%BOOT_MODE%"=="mbr" (
    set "IMAGE_PATH=%SCRIPT_DIR%dist\%ARCH%\os.img"
) else if /I "%BOOT_MODE%"=="efi" (
    set "IMAGE_PATH=%SCRIPT_DIR%dist\%ARCH%\os-efi.img"
) else (
    echo BOOT_MODE must be mbr or efi.
    exit /b 1
)
rem IMAGE=path boots another image, for example one of a TOOLCHAIN=gnu build.
if defined IMAGE set "IMAGE_PATH=%IMAGE%"

rem Set SDOS_QEMU_EXE to override the automatic QEMU executable lookup.
if defined SDOS_QEMU_EXE (
    set "QEMU_EXE=%SDOS_QEMU_EXE%"
) else if exist "D:\Programs\Qemu\Main\qemu\qemu-system-x86_64.exe" (
    set "QEMU_EXE=D:\Programs\Qemu\Main\qemu\qemu-system-x86_64.exe"
) else (
    set "QEMU_EXE=qemu-system-x86_64.exe"
)

if not exist "!IMAGE_PATH!" (
    echo Image not found at "!IMAGE_PATH!"
    echo Run ARCH=%ARCH% ./build.sh and ARCH=%ARCH% ./package.sh --%BOOT_MODE%-img from Debian WSL first.
    exit /b 1
)
if /I "!QEMU_EXE!"=="qemu-system-x86_64.exe" (
    where qemu-system-x86_64.exe >nul 2>&1
    if errorlevel 1 (
        echo qemu-system-x86_64.exe was not found in PATH.
        echo Install QEMU or set SDOS_QEMU_EXE to its full path.
        exit /b 1
    )
)

rem Newer versions of QEMU do not have this property any more.
if /I "%AUDIO_DEVICE%"=="hda" (
    "!QEMU_EXE!" -device hda-duplex,help 2>nul | findstr /C:"use-timer" >nul && set "AUDIO_DEVICE_ARGS=!AUDIO_DEVICE_ARGS!,use-timer=off"
)

set "FIRMWARE_ARGS="
if /I "%BOOT_MODE%"=="efi" (
    if not defined EFI_FIRMWARE if exist "D:\Programs\Qemu\Main\qemu\share\edk2-i386-code.fd" set "EFI_FIRMWARE=D:\Programs\Qemu\Main\qemu\share\edk2-i386-code.fd"
    if not defined EFI_FIRMWARE if exist "C:\Program Files\qemu\share\edk2-i386-code.fd" set "EFI_FIRMWARE=C:\Program Files\qemu\share\edk2-i386-code.fd"
    if not defined EFI_VARS_TEMPLATE if exist "D:\Programs\Qemu\Main\qemu\share\edk2-i386-vars.fd" set "EFI_VARS_TEMPLATE=D:\Programs\Qemu\Main\qemu\share\edk2-i386-vars.fd"
    if not defined EFI_VARS_TEMPLATE if exist "C:\Program Files\qemu\share\edk2-i386-vars.fd" set "EFI_VARS_TEMPLATE=C:\Program Files\qemu\share\edk2-i386-vars.fd"
    if not defined EFI_FIRMWARE (
        echo IA32 UEFI firmware was not found.
        echo Set EFI_FIRMWARE and EFI_VARS_TEMPLATE to the IA32 pflash files.
        exit /b 1
    )
    if not defined EFI_VARS_TEMPLATE (
        echo IA32 UEFI variable template was not found.
        exit /b 1
    )
    if not exist "!EFI_FIRMWARE!" (
        echo IA32 UEFI firmware not found at "!EFI_FIRMWARE!".
        exit /b 1
    )
    if not exist "!EFI_VARS_TEMPLATE!" (
        echo IA32 UEFI variable template not found at "!EFI_VARS_TEMPLATE!".
        exit /b 1
    )
    if not exist "%SCRIPT_DIR%build\obj\%ARCH%" mkdir "%SCRIPT_DIR%build\obj\%ARCH%"
    set "EFI_VARS=%SCRIPT_DIR%build\obj\%ARCH%\edk2-i386-vars.fd"
    if not exist "!EFI_VARS!" copy /Y "!EFI_VARS_TEMPLATE!" "!EFI_VARS!" >nul
    rem Refresh the writable copy when the firmware template is newer, like qemu.sh.
    powershell -NoProfile -Command "exit [int]((Get-Item -LiteralPath $env:EFI_VARS_TEMPLATE).LastWriteTimeUtc -gt (Get-Item -LiteralPath $env:EFI_VARS).LastWriteTimeUtc)" >nul 2>nul
    if errorlevel 1 copy /Y "!EFI_VARS_TEMPLATE!" "!EFI_VARS!" >nul
    set FIRMWARE_ARGS=-drive if=pflash,format=raw,unit=0,readonly=on,file="!EFI_FIRMWARE!" -drive if=pflash,format=raw,unit=1,file="!EFI_VARS!"
)

if /I "%STORAGE_MODE%"=="usb" goto run_usb
if /I "%STORAGE_MODE%"=="ide" goto run_ide
echo Usage: set ARCH=i686 ^& set BOOT_MODE=mbr^|efi ^& qemu.bat [usb^|ide]
exit /b 1

:run_usb
if /I "%ARCH%"=="x86_64" if /I "%ACCEL%"=="tcg" echo   SDVM requires Windows QEMU 10.2 or newer for nested AMD-V.
echo Booting SDOS from USB storage...
echo   Architecture: %ARCH%  Firmware: %BOOT_MODE%
echo   CPU: %CPU% ^(empty means QEMU default^)
echo   RAM: %RAM%  Accelerator: %ACCEL%  IRQ chip: !IRQCHIP_LABEL!  Host OpenGL: %QEMU_GL%  Audio: %AUDIO%
"!QEMU_EXE!" ^
    -M pc,accel=%ACCEL%!IRQCHIP_ARG!,i8042=on,usb=on,vmport=off !FIRMWARE_ARGS! ^
    -m "%RAM%" !CPU_ARGS! ^
    -display gtk,gl=%QEMU_GL%,grab-on-hover=on ^
    -vga std !DISPLAY_ARGS! ^
    -audiodev %AUDIO%,id=sdosaudio ^
    !AUDIO_DEVICE_ARGS! ^
    -drive if=none,id=sdosusb,media=disk,format=raw,file="!IMAGE_PATH!" ^
    -device qemu-xhci,id=sdxhci ^
    -device usb-storage,bus=sdxhci.0,drive=sdosusb,bootindex=1 ^
    -netdev user,id=sdnet0 ^
    -device rtl8139,netdev=sdnet0 ^
    -boot order=c,menu=off
exit /b %ERRORLEVEL%

:run_ide
if /I "%ARCH%"=="x86_64" if /I "%ACCEL%"=="tcg" echo   SDVM requires Windows QEMU 10.2 or newer for nested AMD-V.
echo Booting SDOS from IDE storage...
echo   Architecture: %ARCH%  Firmware: %BOOT_MODE%
echo   CPU: %CPU% ^(empty means QEMU default^)
echo   RAM: %RAM%  Accelerator: %ACCEL%  IRQ chip: !IRQCHIP_LABEL!  Host OpenGL: %QEMU_GL%  Audio: %AUDIO%
"!QEMU_EXE!" ^
    -M pc,accel=%ACCEL%!IRQCHIP_ARG!,i8042=on,usb=on,vmport=off !FIRMWARE_ARGS! ^
    -m "%RAM%" !CPU_ARGS! ^
    -display gtk,gl=%QEMU_GL%,grab-on-hover=on ^
    -vga std !DISPLAY_ARGS! ^
    -audiodev %AUDIO%,id=sdosaudio ^
    !AUDIO_DEVICE_ARGS! ^
    -drive if=ide,index=0,media=disk,format=raw,file="!IMAGE_PATH!" ^
    -netdev user,id=sdnet0 ^
    -device rtl8139,netdev=sdnet0 ^
    -boot c
exit /b %ERRORLEVEL%
