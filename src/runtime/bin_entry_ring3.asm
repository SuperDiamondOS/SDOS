[BITS 32]
; i686 flat application entry for SDOS_RING=3 apps. The kernel recognises
; the 'SDR3' tag at offset 2 and enters the app at CPL 3 with a syscall API.

global _start
extern app_main
extern __bss_start
extern __bss_end

_start:
    jmp short .begin
    db 'SDR3'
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
