%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
BITS SDOS_BITS
section .text
global _start
extern iso9660_driver
extern storage_fs_driver
_start:
db 'KLIB'
dw 2,2
dw 1,0
dd driver_entry-_start
db 'iso9660_driver',0
times 24-15 db 0
dw 2,0
dd storage_entry-_start
db 'storage_fs_driver',0
times 24-18 db 0
driver_entry: jmp iso9660_driver
storage_entry: jmp storage_fs_driver
section .note.GNU-stack noalloc noexec nowrite progbits
