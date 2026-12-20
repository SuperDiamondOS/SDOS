; Hello world in x86_64 assembly. Builds with every SDOS assembler:
;   NASM   /SDOS/PROGRAMS/SDCUTILS/EXAMPLES/ASM/HELLO.ASM     (Netwide Assembler)
;   SDCASM /SDOS/PROGRAMS/SDCUTILS/EXAMPLES/ASM/HELLO.ASM     (SDC_ASM_COMPILER)
; Both write HELLO.BIN to the current folder; run it with: HELLO
; The kernel calls _start(struct KernelApi* api) at ring 3 (api in rdi).
%include "SDOSAPI.INC"
bits 64
default rel

section .text
global _start
_start:
    push rbx                    ; keep rsp 16-byte aligned for calls
    mov rbx, rdi                ; rbx = KernelApi*
    lea rdi, [message]
    call [rbx + API_print]
    lea rdi, [count_text]
    mov ecx, 5
.loop:                          ; print "5 4 3 2 1"
    mov al, cl
    add al, '0'
    mov [rdi], al
    push rcx
    push rdi
    call [rbx + API_print]
    pop rdi
    pop rcx
    loop .loop
    lea rdi, [newline]
    call [rbx + API_print]
    pop rbx
    ret

section .data
message:    db "Hello from assembly on SDOS!", 10, 0
count_text: db "0 ", 0
newline:    db 10, 0
