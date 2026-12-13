[BITS 16]

global _start
extern kmain
extern __bss_start
extern __bss_end

_start:
    cld
    call setup_boot_video
    call enable_a20
    cli
    lgdt [cs:boot_gdt_ptr-$$]
    mov eax,cr0
    or eax,1
    mov cr0,eax
    jmp dword 0x08:protected_entry

%include "video16.inc"

; BOOT2 loads modules and the kernel above 1 MiB, so A20 must be on before
; protected mode. Haswell and newer chipsets have no A20 gate (always on) and
; return after the first check. Older machines try BIOS, fast A20, then the
; keyboard controller. Every KBC wait is bounded for legacy-free hardware.
enable_a20:
    call a20_enabled
    jnz .done
    mov ax,0x2401
    int 0x15
    call a20_enabled
    jnz .done
    in al,0x92
    test al,2
    jnz .kbc
    or al,2
    and al,0xfe              ; bit 0 would reset the machine
    out 0x92,al
    call a20_enabled
    jnz .done
.kbc:
    cli
    call kbc_wait_input
    mov al,0xd1              ; write output port
    out 0x64,al
    call kbc_wait_input
    mov al,0xdf              ; A20 on, CPU reset line released
    out 0x60,al
    call kbc_wait_input
    sti
.done:
    ret

kbc_wait_input:
    push cx
    mov cx,0xffff
.loop:
    in al,0x64
    test al,2
    jz .ready
    loop .loop
.ready:
    pop cx
    ret

; Returns AX=1 and ZF clear when A20 is enabled. 0000:0500 and FFFF:0510
; alias only when address line 20 is masked. Both bytes are restored.
a20_enabled:
    pushf
    push ds
    push es
    push si
    push di
    cli
    xor ax,ax
    mov es,ax
    not ax
    mov ds,ax
    mov di,0x0500
    mov si,0x0510
    mov al,[es:di]
    mov ah,[ds:si]
    push ax
    mov byte [es:di],0x00
    mov byte [ds:si],0xff
    cmp byte [es:di],0xff    ; equal means the write wrapped to 0x000500
    pop ax
    mov [ds:si],ah
    mov [es:di],al
    mov ax,0
    je .result
    inc ax
.result:
    pop di
    pop si
    pop es
    pop ds
    popf
    test ax,ax
    ret
align 8
boot_gdt:
    dq 0,0x00cf9a000000ffff,0x00cf92000000ffff
boot_gdt_ptr:
    dw 23
    dd boot_gdt

[BITS 32]
protected_entry:
    mov ax,0x10
    mov ds,ax
    mov es,ax
    mov fs,ax
    mov gs,ax
    mov ss,ax
    mov esp,0x90000
    cld
    xor eax, eax
    mov edi, __bss_start
    mov ecx, __bss_end
    sub ecx, edi
    rep stosb
    call kmain

.hang:
    cli
    hlt
    jmp .hang
