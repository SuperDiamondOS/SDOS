bits 64
section .text
global sdvm_enter
; System V: rdi = VmRegs, esi = launched. Host IF must be clear.
; Host RSP lives in the VMCS, so guest registers never supply a host pointer.
sdvm_enter:
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    push rdi
    push rsi
    mov eax,0x6c14
    vmwrite rax,rsp
    jna .fail
    lea rdx,[rel .exit]
    mov eax,0x6c16
    vmwrite rax,rdx
    jna .fail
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
    mov rax,[rax]
    cmp qword [rsp],0
    jne .resume
    vmlaunch
    jmp .fail
.resume:
    vmresume
.fail:
    mov eax,1
    jmp .restore
.exit:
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
    mov rdi,[rsp+128]
    mov rsi,rsp
    mov ecx,15
    rep movsq
    add rsp,120
    xor eax,eax
.restore:
    add rsp,16
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret
section .note.GNU-stack noalloc noexec nowrite progbits
section .text
global sdvm_host_irq
sdvm_host_irq:
    sub edi,32
    cmp edi,15
    ja .done
    lea rax,[rel .table]
    imul edi,edi,3
    add rax,rdi
    jmp rax
.table:
%assign irq 32
%rep 16
    int irq
    ret
%assign irq irq+1
%endrep
.done:
    ret
