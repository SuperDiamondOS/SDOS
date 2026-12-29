%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern appbox_is_app_impl, appbox_permission_impl, appbox_request_impl, appbox_icon_set_impl, appbox_icon_remove_impl
%macro EXPORT 2
    dw %1, 0
    dd (entry_%1 - $$)
%%name:
    db %2, 0
    times 24 - ($ - %%name) db 0
%endmacro
db 'KLIB'
dw 2, 5
EXPORT 1, 'appbox_is_app'
EXPORT 2, 'appbox_permission'
EXPORT 3, 'appbox_request'
EXPORT 4, 'appbox_icon_set'
EXPORT 5, 'appbox_icon_remove'
align 16, db 0
_start:
entry_1: jmp appbox_is_app_impl
entry_2: jmp appbox_permission_impl
entry_3: jmp appbox_request_impl
entry_4: jmp appbox_icon_set_impl
entry_5: jmp appbox_icon_remove_impl
section .note.GNU-stack noalloc noexec nowrite progbits
