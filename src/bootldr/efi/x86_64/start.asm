; BOOTX64.EFI: entry, calls of the firmware, and the way down to 32-bit mode.
[BITS 64]
default rel
section .text
extern loader_main
global efi_entry, efi_call, cpu_rdmsr, cpu_wrmsr, cpu_irq_off, pci_read, pci_write
global stub_start, stub_end, stub_enter

; The firmware uses the Microsoft calling convention (RCX, RDX, R8, R9, stack, RDI and RSI are
; kept); everything else here uses that of System V.
efi_entry:
    push rbp
    mov rbp,rsp
    push rdi
    push rsi
    push rbx
    push r12
    push r13
    push r14
    push r15
    sub rsp,8
    and rsp,-16
    cld
    mov rdi,rcx
    mov rsi,rdx
    call loader_main
    lea rsp,[rbp-56]
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rsi
    pop rdi
    pop rbp
    ret

; u64 efi_call(void* function, u64 a, u64 b, u64 c, u64 d, u64 e)
efi_call:
    push rbp
    mov rbp,rsp
    sub rsp,48
    and rsp,-16
    mov rax,rdi
    mov [rsp+32],r9
    mov r9,r8
    mov r8,rcx
    mov rcx,rsi
    call rax
    cld
    leave
    ret

cpu_rdmsr:                      ; u64 cpu_rdmsr(u32 number)
    mov ecx,edi
    rdmsr
    shl rdx,32
    or rax,rdx
    ret
cpu_wrmsr:                      ; void cpu_wrmsr(u32 number, u64 value)
    mov ecx,edi
    mov eax,esi
    mov rdx,rsi
    shr rdx,32
    wrmsr
    ret
cpu_irq_off:
    cli
    ret
pci_read:                       ; u32 pci_read(u32 place): bus << 16 | device << 11 | function << 8 | register
    mov eax,edi
    or eax,0x80000000
    mov dx,0xcf8
    out dx,eax
    mov dx,0xcfc
    in eax,dx
    ret
pci_write:                      ; void pci_write(u32 place, u32 value)
    mov eax,edi
    or eax,0x80000000
    mov dx,0xcf8
    out dx,eax
    mov eax,esi
    mov dx,0xcfc
    out dx,eax
    ret

; void stub_enter(void* stub): the copy of the code below, in a page that nothing is copied over.
stub_enter:
    jmp rdi

; Runs at any address below 4 GiB. Right after it, in the same page, follows struct Move moves[]
; (u32 from, to, bytes), ended by bytes = 0. RDI is the address of this copy.
; It leaves long mode, moves everything to where the kernel expects it, and starts the kernel.
align 16
stub_start:
    cli
    lea rax,[rdi+(stub_gdt-stub_start)]
    mov [rdi+(stub_gdt_pointer-stub_start)+2],rax
    lgdt [rdi+(stub_gdt_pointer-stub_start)]
    lea rax,[rdi+(.narrow-stub_start)]
    mov [rdi+(stub_far-stub_start)],eax
    lea rsp,[rdi+4096]
    jmp far dword [rdi+(stub_far-stub_start)]
[BITS 32]
.narrow:
    mov ax,0x10
    mov ds,ax
    mov es,ax
    mov ss,ax
    mov eax,cr0
    and eax,0x7fffffff          ; paging off ends long mode
    mov cr0,eax
    xor eax,eax
    mov cr3,eax
    mov ecx,0xc0000080
    rdmsr
    and eax,~0x901              ; LME, NXE and SCE off
    wrmsr
    xor eax,eax
    mov cr4,eax
    mov eax,0x11                ; PE and ET: caches on, no write protection
    mov cr0,eax
    mov ebx,edi
    add ebx,stub_end-stub_start
.move:
    mov ecx,[ebx+8]
    jecxz .done
    mov esi,[ebx]
    mov edi,[ebx+4]
    mov edx,ecx
    shr ecx,2
    rep movsd
    mov ecx,edx
    and ecx,3
    rep movsb
    add ebx,12
    jmp .move
.done:
    ; From here on only what has been moved counts.
    lgdt [LOW_GDT_POINTER]
    mov ax,0x10
    mov ds,ax
    mov es,ax
    mov fs,ax
    mov gs,ax
    mov ss,ax
    mov esp,0x90000
    push dword LOW_API
    push dword 0                ; where a caller would be
    xor ebp,ebp
    jmp 0x08:0x00200000
LOW_API equ 0x10000
LOW_GDT_POINTER equ 0x10140
align 8
stub_gdt:
    dq 0,0x00cf9a000000ffff,0x00cf92000000ffff
stub_gdt_pointer:
    dw 23
    dq 0
align 4
stub_far:
    dd 0
    dw 8
align 4
stub_end:
section .note.GNU-stack noalloc noexec nowrite progbits
