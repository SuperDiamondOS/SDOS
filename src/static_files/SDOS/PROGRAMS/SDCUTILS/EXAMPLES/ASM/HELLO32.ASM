; Hello world in i686 assembly. On an i686 image:
;   SDCASM /SDOS/PROGRAMS/SDCUTILS/EXAMPLES/ASM/HELLO32.ASM
; elsewhere add --target=i686. It writes HELLO32.BIN to the current folder.
; The kernel calls _start(struct KernelApi* api): api is at [esp+4]. An app
; that starts with this jump and the tag 'SDR3' runs at ring 3.
bits 32

section .text
global _start
_start:
    jmp short .begin
    db 'SDR3'
.begin:
    push ebx
    push esi
    mov ebx, [esp + 12]         ; ebx = KernelApi* (two registers were pushed)
    push message
    call [ebx + API_print]
    add esp, 4                  ; cdecl: the caller removes the arguments
    mov esi, 5
.loop:                          ; print "5 4 3 2 1"
    mov eax, esi
    add al, '0'
    mov [count_text], al
    push count_text
    call [ebx + API_print]
    add esp, 4
    dec esi
    jnz .loop
    push newline
    call [ebx + API_print]
    add esp, 4
    pop esi
    pop ebx
    ret

section .data
message:    db "Hello from assembly on SDOS!", 10, 0
count_text: db "0 ", 0
newline:    db 10, 0
