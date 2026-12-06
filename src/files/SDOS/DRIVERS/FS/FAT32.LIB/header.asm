%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]

; SDOS FAT32.LIB binary format (KLIB v2).

%define LIB_VERSION 2
%define NAME_SIZE 24

extern fat32_init
extern fat32_reset
extern fat32_set_boot_hint
extern fat32_read_file
extern fat32_write_file
extern fat32_delete_file
extern fat32_mkdir
extern fat32_rmdir
extern fat32_rename
extern fat32_is_dir
extern fat32_is_file
extern disk_register
extern disk_get_count
extern disk_read_sector
extern disk_write_sector

section .text
global _start
global fat32_api
global fat32_driver_init
global fat32_driver_reset
global fat32_driver_set_boot_hint
global fat32_driver_read_file
global fat32_driver_write_file
global fat32_driver_delete_file
global fat32_driver_mkdir
global fat32_driver_rmdir
global fat32_driver_rename
global fat32_driver_is_dir
global fat32_driver_is_file
global fat32_driver_disk_register
global fat32_driver_disk_count
global fat32_driver_disk_read
global fat32_driver_disk_write

%macro EXPORT 3
    dw %1
    dw 0
    dd (%3 - $$)
%%name_start:
    db %2, 0
    times NAME_SIZE - ($ - %%name_start) db 0
%endmacro

db 'K','L','I','B'
dw LIB_VERSION
dw 16

EXPORT 1, "fat32_api", fat32_api
EXPORT 2, "fat32_init", fat32_driver_init
EXPORT 3, "fat32_reset", fat32_driver_reset
EXPORT 4, "fat32_set_boot_hint", fat32_driver_set_boot_hint
EXPORT 5, "fat32_read_file", fat32_driver_read_file
EXPORT 6, "fat32_write_file", fat32_driver_write_file
EXPORT 7, "fat32_delete_file", fat32_driver_delete_file
EXPORT 8, "fat32_mkdir", fat32_driver_mkdir
EXPORT 9, "fat32_rmdir", fat32_driver_rmdir
EXPORT 10, "fat32_rename", fat32_driver_rename
EXPORT 11, "fat32_is_dir", fat32_driver_is_dir
EXPORT 12, "fat32_is_file", fat32_driver_is_file
EXPORT 13, "disk_register", fat32_driver_disk_register
EXPORT 14, "disk_get_count", fat32_driver_disk_count
EXPORT 15, "disk_read_sector", fat32_driver_disk_read
EXPORT 16, "disk_write_sector", fat32_driver_disk_write

align 16, db 0

_start:
    jmp fat32_api

fat32_api:
    mov eax, 1
    ret

fat32_driver_init:
    jmp fat32_init

fat32_driver_reset:
    jmp fat32_reset

fat32_driver_set_boot_hint:
    jmp fat32_set_boot_hint

fat32_driver_read_file:
    jmp fat32_read_file

fat32_driver_write_file:
    jmp fat32_write_file

fat32_driver_delete_file:
    jmp fat32_delete_file

fat32_driver_mkdir:
    jmp fat32_mkdir

fat32_driver_rmdir:
    jmp fat32_rmdir

fat32_driver_rename:
    jmp fat32_rename

fat32_driver_is_dir:
    jmp fat32_is_dir

fat32_driver_is_file:
    jmp fat32_is_file

fat32_driver_disk_register:
    jmp disk_register

fat32_driver_disk_count:
    jmp disk_get_count

fat32_driver_disk_read:
    jmp disk_read_sector

fat32_driver_disk_write:
    jmp disk_write_sector

section .note.GNU-stack noalloc noexec nowrite progbits
