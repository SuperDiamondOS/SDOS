; The way of another processor from real mode into the kernel, and the interrupts that
; processors send each other (see smp.c and core/task/cpus.h).
%define PAGE_AT 0x8000              ; smp.c copies cpus_trampoline there
%define AT(label) (label-cpus_trampoline+PAGE_AT)
section .text
global cpus_trampoline, cpus_trampoline_end, cpus_trampoline_data
global cpus_timer_entry, cpus_wake_entry, cpus_flush_entry
extern cpus_main, cpus_tick, cpus_end_of_interrupt, cpus_flush_now

align 16
[BITS 16]
cpus_trampoline:
    cli
    cld
    xor ax,ax
    mov ds,ax
    o32 lgdt [AT(cpus_trampoline_data.gdt)]
    mov eax,cr0
    or al,1
    mov cr0,eax
    jmp dword 0x08:AT(.protected)
[BITS 32]
.protected:
    mov ax,0x10
    mov ds,ax
    mov es,ax
    mov ss,ax
    mov eax,[AT(cpus_trampoline_data.cr4)]
    mov cr4,eax
    mov eax,0x800000                ; the kernel's page tables
    mov cr3,eax
    mov ecx,0xc0000080
    mov eax,[AT(cpus_trampoline_data.efer)]
    xor edx,edx
    wrmsr
    mov eax,[AT(cpus_trampoline_data.cr0)]
    mov cr0,eax
    jmp 0x18:AT(.long)
[BITS 64]
.long:
    mov ax,0x20
    mov ds,ax
    mov es,ax
    mov ss,ax
    xor eax,eax
    mov fs,ax
    mov gs,ax
    mov rsp,[abs AT(cpus_trampoline_data.stack)]
    mov edi,[abs AT(cpus_trampoline_data.index)]
    xor ebp,ebp
    fninit
    mov rax,cpus_main
    call rax                        ; does not return
align 8
cpus_trampoline_data:               ; struct Start in smp.c
.gdt: times 16 db 0
.stack: dq 0
.index: dd 0
.cr0: dd 0
.cr4: dd 0
.efer: dd 0
cpus_trampoline_end:

%macro SAVE 0
    cld
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    mov rbx,rsp
    mov rdi,rsp
    and rsp,-16
%endmacro
%macro RESTORE 0
    mov rsp,rbx
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    iretq
%endmacro
cpus_timer_entry:
    SAVE
    call cpus_tick
    RESTORE
cpus_wake_entry:                    ; only ends the hlt
    SAVE
    call cpus_end_of_interrupt
    RESTORE
cpus_flush_entry:
    SAVE
    call cpus_flush_now
    RESTORE
section .note.GNU-stack noalloc noexec nowrite progbits
