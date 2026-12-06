bits 64
section .text
global sdvm_svm_enter
; RDI registers, RSI guest VMCB, RDX separate host VMLOAD/VMSAVE page.
; IRQs are masked by GIF until the host's complete extended state is restored.
sdvm_svm_enter:
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    push rdi
    push rsi
    push rdx
    clgi
    mov rax,rdx
    vmsave
    mov rax,rsi
    vmload
    mov rax,rdi
    mov rbx,[rax+8]
    mov rcx,[rax+16]
    mov rdx,[rax+24]
    mov rsi,[rax+32]
    mov rdi,[rax+40]
    mov rbp,[rax+48]
    mov r8,[rax+56]
    mov r9,[rax+64]
    mov r10,[rax+72]
    mov r11,[rax+80]
    mov r12,[rax+88]
    mov r13,[rax+96]
    mov r14,[rax+104]
    mov r15,[rax+112]
    mov rax,[rsp+8]
    ; V_INTR_MASKING uses host IF=1 for physical IRQ exits even under guest CLI.
    sti
    vmrun
    cli
    vmsave
    push r15
    push r14
    push r13
    push r12
    push r11
    push r10
    push r9
    push r8
    push rbp
    push rdi
    push rsi
    push rdx
    push rcx
    push rbx
    push rax
    cld
    mov rax,[rsp+120]
    vmload
    mov rdi,[rsp+136]
    mov rsi,rsp
    mov ecx,15
    rep movsq
    add rsp,144
    stgi
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret
section .note.GNU-stack noalloc noexec nowrite progbits
