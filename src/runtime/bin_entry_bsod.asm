[BITS 32]
; i686 flat application entry for SDOS_I_LOVE_BSODS=1 ring 0 apps. The 'SDB0'
; tag at offset 2 tells the kernel not to guard the app: a CPU fault halts
; the machine with the exception screen instead of stopping only the app.

global _start
extern app_main
extern __bss_start
extern __bss_end

_start:
    jmp short .begin
    db 'SDB0'
.begin:
    cld
    xor eax, eax
    mov edi, __bss_start
    mov ecx, __bss_end
    sub ecx, edi
    shr ecx, 2
    rep stosd
    push dword [esp + 4]
    call app_main
    add esp, 4
    ret

section .note.GNU-stack noalloc noexec nowrite progbits