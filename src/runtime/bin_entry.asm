[BITS 32]

global _start
extern app_main
extern __bss_start
extern __bss_end

_start:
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

.hang:
    cli
    hlt
    jmp .hang

section .note.GNU-stack noalloc noexec nowrite progbits
