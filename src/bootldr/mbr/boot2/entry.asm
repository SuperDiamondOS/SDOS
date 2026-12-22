[BITS 16]

global _start
extern kmain
extern __bss_start
extern __bss_end

_start:
    cld
    ; 0x504 says how this start came about (core/boot/soft_boot.h). After a
    ; SEMIREBOOT the firmware's framebuffer, if any, is still on; otherwise the
    ; screen only has to go back to text.
    xor ax,ax
    mov ds,ax
    mov dword [0x0508],0
    cmp dword [0x0504],0x494d4553
    mov dword [0x0504],0x534f4942
    jne .cold
    mov dword [0x0508],1
    cmp dword [0x0f00],0x42464453
    je .video_ready
    mov ax,3
    int 0x10
    jmp .video_ready
.cold:
    call setup_boot_video
.video_ready:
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
; 0x08/0x10: flat 32-bit code/data. 0x18/0x20: 16-bit code (base = BOOT2's
; load address, so offsets are label-$$) and data, used to drop back to real
; mode for BIOS disk calls.
boot_gdt:
    dq 0,0x00cf9a000000ffff,0x00cf92000000ffff
    dq 0x00009a010000ffff,0x000092000000ffff
boot_gdt_ptr:
    dw 39
    dd boot_gdt

; ---------------------------------------------------------------------------
; u32 bios_int13(u32 ax, u32 dap)
; Runs INT 13h in real mode on the BIOS boot drive (DL saved at 0:0500 by the
; MBR) with AX=ax, DS:SI=0:dap. dap and its buffer must be below 64 KiB.
; Returns the BIOS AX in bits 0-15 and the carry flag in bit 16. Interrupts
; stay disabled in protected mode; BOOT2 never reprograms the PIC, so the
; BIOS sees the hardware exactly as it left it.
; ---------------------------------------------------------------------------
[BITS 32]
global bios_int13
bios_int13:
    push ebp
    push ebx
    push esi
    push edi
    mov eax,[esp+20]
    mov [rm_ax],eax
    mov eax,[esp+24]
    mov [rm_si],eax
    mov [pm_esp],esp
    sidt [pm_idt]
    cli
    jmp 0x18:(rm_enter-$$)

[BITS 16]
rm_enter:
    mov ax,0x20
    mov ds,ax
    mov es,ax
    mov fs,ax
    mov gs,ax
    mov ss,ax
    mov eax,cr0
    and eax,0xfffffffe
    mov cr0,eax
    jmp 0x1000:(rm_body-$$)
rm_body:
    xor ax,ax
    mov ds,ax
    mov es,ax
    mov fs,ax
    mov gs,ax
    mov ss,ax
    mov sp,0x7000
    lidt [cs:rm_ivt-$$]
    mov eax,[cs:rm_ax-$$]
    mov esi,[cs:rm_si-$$]
    mov dl,[0x0500]
    sti
    int 0x13
    cli
    setc bl
    mov [cs:rm_ax-$$],ax
    mov [cs:rm_cf-$$],bl
    lgdt [cs:boot_gdt_ptr-$$]
    mov eax,cr0
    or eax,1
    mov cr0,eax
    jmp dword 0x08:pm_return

[BITS 32]
pm_return:
    mov ax,0x10
    mov ds,ax
    mov es,ax
    mov fs,ax
    mov gs,ax
    mov ss,ax
    mov esp,[pm_esp]
    lidt [pm_idt]
    movzx eax,word [rm_ax]
    movzx ebx,byte [rm_cf]
    shl ebx,16
    or eax,ebx
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret

align 4
rm_ax: dd 0
rm_si: dd 0
pm_esp: dd 0
rm_cf: db 0
align 2
pm_idt: dw 0
        dd 0
rm_ivt: dw 0x3ff
        dd 0
[BITS 16]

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
