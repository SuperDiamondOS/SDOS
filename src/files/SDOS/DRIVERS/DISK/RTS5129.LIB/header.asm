; SPDX-License-Identifier: GPL-2.0-only
%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
BITS SDOS_BITS
section .text
global _start
extern disk_driver, disk_usb_bind, disk_enumerate, disk_media, rtsx_info
extern disk_media_state, disk_media_present
_start:
db 'KLIB'
dw 2,7
dw 1,0
dd driver_entry-_start
db 'disk_driver',0
times 24-12 db 0
dw 2,0
dd bind_entry-_start
db 'disk_usb_bind',0
times 24-14 db 0
dw 3,0
dd enumerate_entry-_start
db 'disk_enumerate',0
times 24-15 db 0
dw 4,0
dd media_entry-_start
db 'disk_media',0
times 24-11 db 0
dw 5,0
dd info_entry-_start
db 'rtsx_info',0
times 24-10 db 0
dw 6,0
dd state_entry-_start
db 'disk_media_state',0
times 24-17 db 0
dw 7,0
dd present_entry-_start
db 'disk_media_present',0
times 24-19 db 0
driver_entry: jmp disk_driver
bind_entry: jmp disk_usb_bind
enumerate_entry: jmp disk_enumerate
media_entry: jmp disk_media
info_entry: jmp rtsx_info
state_entry: jmp disk_media_state
present_entry: jmp disk_media_present
section .note.GNU-stack noalloc noexec nowrite progbits
