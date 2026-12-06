[BITS 16]

global _start
extern kmain
extern __bss_start
extern __bss_end

_start:
    cld
    call setup_boot_video
    cli
    lgdt [cs:boot_gdt_ptr-$$]
    mov eax,cr0
    or eax,1
    mov cr0,eax
    jmp dword 0x08:protected_entry

%include "video16.inc"
align 8
boot_gdt:
    dq 0,0x00cf9a000000ffff,0x00cf92000000ffff
boot_gdt_ptr:
    dw 23
    dd boot_gdt

[BITS 32]
protected_entry:
    mov ax,0x10
    mov ds,ax
    mov es,ax
    mov fs,ax
    mov gs,ax
    mov ss,ax
    mov esp,0x90000
    cld
    xor eax, eax
    mov edi, __bss_start
    mov ecx, __bss_end
    sub ecx, edi
    rep stosb
    call kmain

.hang:
    cli
    hlt
    jmp .hang
