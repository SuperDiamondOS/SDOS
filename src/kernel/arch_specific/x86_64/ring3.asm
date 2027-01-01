[BITS 64]
; CPL 3 entry/exit and the SYSCALL gate (see src/kernel/core/ring3/ring3.c).
; GDT (start.asm): 0x18 kernel code, 0x20 kernel data, 0x38 user code32,
; 0x40 user data, 0x48 user code64. STAR selects the same pairs.
section .text
global ring3_enter
global ring3_leave
global ring0_enter
global ring3_syscall_entries
global ring3_kernel_rsp
extern cpus_enter
extern cpus_leave
extern ring3_activate
extern ring3_syscall64

%define USER_SS (0x40 | 3)
%define USER_CS (0x48 | 3)

; usize ring3_enter(usize entry, usize api, usize user_sp, struct Ring3Frame* frame)
ring3_enter:
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    pushfq
    cli
    mov [rcx], rsp              ; frame->saved_sp
    mov rax, rsp
    and rax, -16
    mov [rcx + 8], rax          ; frame->kstack_top
    mov r12, rdi
    mov r13, rsi
    mov r14, rdx
    mov rdi, rcx
    call ring3_activate         ; IF stays clear until iretq
    call cpus_leave
    push qword USER_SS
    push r14
    push qword 0x202            ; IF=1, IOPL=0: port I/O faults in ring 3
    push qword USER_CS
    push r12
    mov rdi, r13                ; app_main(api)
    xor eax, eax
    xor ebx, ebx
    xor ecx, ecx
    xor edx, edx
    xor esi, esi
    xor ebp, ebp
    xor r8d, r8d
    xor r9d, r9d
    xor r10d, r10d
    xor r11d, r11d
    xor r12d, r12d
    xor r13d, r13d
    xor r14d, r14d
    xor r15d, r15d
    iretq

; void ring3_leave(struct Ring3Frame* frame, usize code): resumes ring3_enter.
ring3_leave:
    cli
    mov ax, 0x20
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov rax, rsi
    mov rsp, [rdi]
    popfq
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret

; usize ring0_enter(usize entry, usize arg, struct Ring3Frame* frame): calls
; entry(arg) in ring 0 with the same saved layout as ring3_enter, so a fault
; in the app can unwind here through ring3_leave (returns 0 normally).
ring0_enter:
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    pushfq
    mov [rdx], rsp              ; frame->saved_sp (rsp is 16-byte aligned here)
    mov rax, rdi
    mov rdi, rsi
    call rax
    popfq
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    xor eax, eax
    ret

; SYSCALL: rax=number, rdi rsi rdx r10 r8 r9 = arguments, rcx=user rip,
; r11=user rflags. FMASK clears IF/TF/DF/AC, so no interrupt can arrive
; before the user stack pointer is saved on this task's kernel stack.
; Every processor has an entry of its own, which knows where its stack is.
%assign n 0
%rep 16
ring3_syscall_entry_%+n:
    mov [rel syscall_user_rsp + n * 8], rsp
    mov rsp, [rel ring3_kernel_rsp + n * 8]
    push qword [rel syscall_user_rsp + n * 8]
    jmp syscall_common
%assign n n+1
%endrep
syscall_common:
    push rcx
    push r11
    push r9
    push r8
    push r10
    push rdx
    push rsi
    push rdi
    push rax
    call cpus_enter
    mov rdi, rsp
    sti
    call ring3_syscall64
    cli
    mov [rsp], rax
    call cpus_leave
    pop rax
    add rsp, 48
    pop r11
    pop rcx
    pop rsp
    o64 sysret

section .bss
align 8
ring3_kernel_rsp: resq 16
syscall_user_rsp: resq 16
section .rodata
align 8
ring3_syscall_entries:
%assign n 0
%rep 16
    dq ring3_syscall_entry_%+n
%assign n n+1
%endrep
section .note.GNU-stack noalloc noexec nowrite progbits
