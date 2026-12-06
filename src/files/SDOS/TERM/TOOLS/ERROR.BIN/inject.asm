%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
bits SDOS_BITS
section .text
global error_inject
error_inject:
    cli
%if SDOS_BITS = 64
    mov r8,rsp
    pushfq
    pop r9
    sub rsp,16
    sidt [rsp]
    mov rax,[rsp+2]
    add rsp,16
    mov ecx,edi
    shl rcx,4
    add rax,rcx
    movzx edx,word [rax]
    movzx ecx,word [rax+6]
    shl rcx,16
    or rdx,rcx
    mov ecx,[rax+8]
    shl rcx,32
    or rdx,rcx
    xor eax,eax
    mov ax,ss
    push rax
    push r8
    push r9
    mov ax,cs
    push rax
    lea rax,[rel .halt]
    push rax
    mov eax,0x60227d00
    bt eax,edi
    jnc .dispatch
    push rsi
.dispatch:
    jmp rdx
%else
    mov edi,[esp+4]
    mov esi,[esp+8]
    pushfd
    pop ebx
    sub esp,8
    sidt [esp]
    mov eax,[esp+2]
    add esp,8
    lea eax,[eax+edi*8]
    movzx edx,word [eax]
    movzx ecx,word [eax+6]
    shl ecx,16
    or edx,ecx
    push ebx
    xor eax,eax
    mov ax,cs
    push eax
    push dword .halt
    ; The legacy i686 IDT does not yet give #CP/#VC an error slot.
    mov eax,0x40027d00
    bt eax,edi
    jnc .dispatch
    push esi
.dispatch:
    jmp edx
%endif
.halt:
    hlt
    jmp .halt
section .note.GNU-stack noalloc noexec nowrite progbits
