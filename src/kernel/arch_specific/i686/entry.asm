[BITS 32]

global _start
extern kext_main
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
    call kext_main
    add esp, 4

.hang:
    cli
    hlt
    jmp .hang
