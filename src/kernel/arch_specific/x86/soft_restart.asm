; SEMIREBOOT, last step: soft_restart.c copies soft_restart_stub to 0x8000 and
; fills the table at 0x8800, then soft_restart_enter leaves paging (and long
; mode), clears RAM and starts the boot sector at 0000:7C00 in real mode.
%define STUB 0x8000
%define AT(label) (label-soft_restart_stub+STUB)
; struct StubTable
%define T_LONG 0x8800
%define T_MBR 0x8804
%define T_BOOT2 0x8808
%define T_BOOT2_WORDS 0x880c
%define T_COUNT 0x8810
%define T_RANGES 0x8814

section .text
global soft_restart_enter, soft_restart_stub, soft_restart_stub_end

; The 32-bit version in the x86_64 kernel is fatal: a CPU in 64-bit mode raises
; #GP when CR0.PG is cleared (QEMU without KVM lets it pass).
%if __BITS__ = 64
[BITS 64]
soft_restart_enter:                 ; (u32 page_table): maps the first 4 MiB
    cli
    mov eax,edi
    mov cr3,rax
    mov esp,STUB+0x1000
    mov eax,AT(gdt_pointer)
    lgdt [rax]
    push 0x08
    push AT(clear)
    retfq
%else
[BITS 32]
soft_restart_enter:                 ; the kernel is identity mapped
    cli
    mov eax,cr0
    and eax,0x7fffffff
    mov cr0,eax
    lgdt [AT(gdt_pointer)]
    jmp 0x08:AT(clear)
%endif

align 16
soft_restart_stub:
gdt:
    dq 0,0x00cf9a000000ffff,0x00cf92000000ffff
    dq 0x00009a000000ffff,0x000092000000ffff     ; 16-bit code and data, base 0
gdt_pointer:
    dw 39
    dq AT(gdt)
real_idt:
    dw 0x3ff
    dd 0

[BITS 32]
clear:
    mov ax,0x10
    mov ds,ax
    mov es,ax
    mov fs,ax
    mov gs,ax
    mov ss,ax
    mov esp,STUB+0x1000
    mov eax,cr0
    and eax,0x7fffffff
    mov cr0,eax
    xor eax,eax
    mov cr3,eax
    cmp dword [T_LONG],0
    je .paging_off
    mov ecx,0xc0000080
    rdmsr
    and eax,~0x901                  ; SCE, LME, NXE
    wrmsr
.paging_off:
    xor eax,eax
    mov cr4,eax
    cld
    mov esi,T_RANGES
    mov edx,[T_COUNT]
.range:
    test edx,edx
    jz .cleared
    mov edi,[esi]
    mov ecx,[esi+4]
    shr ecx,2
    xor eax,eax
    rep stosd
    add esi,8
    dec edx
    jmp .range
.cleared:
    mov esi,[T_MBR]
    mov edi,0x7c00
    mov ecx,128
    rep movsd
    mov esi,[T_BOOT2]
    mov edi,0x10000
    mov ecx,[T_BOOT2_WORDS]
    rep movsd
    mov dword [0x504],0x494d4553    ; SOFT_RESTART_MAGIC
    ; PIC back to the BIOS vectors, only timer and keyboard enabled: no driver
    ; is left to quiet a device that still holds its interrupt line.
    mov al,0x11
    out 0x20,al
    out 0x80,al
    out 0xa0,al
    out 0x80,al
    mov al,0x08
    out 0x21,al
    out 0x80,al
    mov al,0x70
    out 0xa1,al
    out 0x80,al
    mov al,4
    out 0x21,al
    out 0x80,al
    mov al,2
    out 0xa1,al
    out 0x80,al
    mov al,1
    out 0x21,al
    out 0x80,al
    out 0xa1,al
    out 0x80,al
    mov al,0xf8
    out 0x21,al
    mov al,0xff
    out 0xa1,al
    ; Timer back to 18.2 Hz.
    mov al,0x36
    out 0x43,al
    xor al,al
    out 0x40,al
    out 0x80,al
    out 0x40,al
    jmp 0x18:AT(protected16)

[BITS 16]
protected16:
    mov ax,0x20
    mov ds,ax
    mov es,ax
    mov fs,ax
    mov gs,ax
    mov ss,ax
    mov eax,0x10
    mov cr0,eax
    jmp 0:AT(real)
real:
    xor ax,ax
    mov ds,ax
    mov es,ax
    mov fs,ax
    mov gs,ax
    mov ss,ax
    mov sp,0x7c00
    lidt [AT(real_idt)]
    mov al,0x0f                     ; NMI back on
    out 0x70,al
    in al,0x71
    mov dl,[0x500]                  ; the BIOS boot drive
    jmp 0:0x7c00
soft_restart_stub_end:
section .note.GNU-stack noalloc noexec nowrite progbits
