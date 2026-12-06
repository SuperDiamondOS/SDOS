[BITS 32]
section .entry32
global _start
extern kmain64, __bss_start, __bss_end
_start:
    cli
    cld
    ; Preserve the physical 32-bit boot descriptor, never its callable APIs.
    mov eax,[esp+4]
    mov [0x7400],eax
    mov al,0xff
    out 0x21,al
    out 0xa1,al
    mov al,0x80
    out 0x70,al
    ; E820 lives in the null page. Preserve it before installing its guard.
    mov esi,0x5f0
    mov edi,0x7000
    mov ecx,0x310
    rep movsb
    mov eax,0x80000000
    cpuid
    cmp eax,0x80000001
    jb no_long_mode
    mov eax,0x80000001
    cpuid
    test edx,1<<29
    jz no_long_mode
    mov edi,__bss_start
    mov ecx,__bss_end
    sub ecx,edi
    xor eax,eax
    rep stosb
    ; PML4 + PDPT + four PDs + a low-memory PT + a high-address test PD.
    mov edi,0x800000
    mov ecx,0x9000/4
    rep stosd
    mov dword [0x800000],0x801003
    mov edi,0x801000
    mov eax,0x802003
    mov ecx,4
.pdpt:
    mov [edi],eax
    add eax,0x1000
    add edi,8
    loop .pdpt
    mov edi,0x802000
    mov eax,0x83
    mov ecx,2048
.pd:
    mov [edi],eax
    add eax,0x200000
    add edi,8
    loop .pd
    mov dword [0x802000],0x806003
    ; Shared BIOS/VBE handoff data lives in the low page; keep it readable.
    mov dword [0x806000],3
    mov edi,0x806008
    mov eax,0x1003
    mov ecx,511
.pt:
    mov [edi],eax
    add eax,0x1000
    add edi,8
    loop .pt
    ; Virtual 4 GiB -> reserved physical 16 MiB, for a real 64-bit pointer test.
    mov dword [0x801020],0x807003
    mov dword [0x807000],0x01000083
    lgdt [gdt_ptr]
    mov eax,cr4
    or eax,(1<<5)|(1<<9)|(1<<10)
    mov cr4,eax
    mov eax,0x800000
    mov cr3,eax
    mov ecx,0xc0000080
    rdmsr
    or eax,1<<8
    wrmsr
    mov eax,cr0
    and eax,~12
    or eax,0x80010003
    mov cr0,eax
    jmp 0x18:long_entry
no_long_mode:
    mov esi,no_long_text
.print:
    lodsb
    test al,al
    jz .halt
    out 0xe9,al
    jmp .print
.halt:
    hlt
    jmp .halt
no_long_text: db 'SDOS x86_64: CPU has no long-mode support',10,0
align 8
gdt:
    dq 0,0x00cf9a000000ffff,0x00cf92000000ffff
    dq 0x00af9a000000ffff,0x00cf92000000ffff
global tss_descriptor
tss_descriptor: dq 0,0
gdt_ptr: dw gdt_ptr-gdt-1
    dq gdt
[BITS 64]
long_entry:
    mov ax,0x20
    mov ds,ax
    mov es,ax
    mov ss,ax
    xor eax,eax
    mov fs,ax
    mov gs,ax
    mov rsp,0x90000
    xor ebp,ebp
    fninit
    call kmain64
.halt:
    cli
    hlt
    jmp .halt
section .note.GNU-stack noalloc noexec nowrite progbits
