[BITS 16]
[ORG 0x7C00]

%ifndef KERNEL_SECTORS
%define KERNEL_SECTORS 1
%endif

KERNEL_SEG equ 0x1000
KERNEL_OFFSET equ 0x0000
KERNEL_ADDR equ 0x10000
E820_COUNT equ 0x05F0
E820_MAGIC equ 0x05F4
E820_BUFFER equ 0x0600
E820_MAX_ENTRIES equ 32
SMAP_MAGIC equ 0x534D4150

start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    sti

    mov [boot_drive], dl
    mov [0x0500], dl
    call detect_memory_map

    mov si, loading_msg
    call print_string

    mov bx, payload_table
    mov cx, PAYLOAD_COUNT
.load_payload:
    mov ax, [bx]
    mov [dap_segment], ax
    mov word [dap_offset], 0
    mov ax, [bx + 2]
    mov [dap_sector_count], ax
    mov eax, [bx + 4]
    mov [dap_lba_low], eax
    mov dword [dap_lba_high], 0
    push bx
    push cx
    mov si, dap
    mov ah, 0x42
    mov dl, [boot_drive]
    int 0x13
    pop cx
    pop bx
    jc disk_error
    add bx, 8
    loop .load_payload

    jmp KERNEL_SEG:KERNEL_OFFSET

disk_error:
    mov si, disk_error_msg
    call print_string

halt:
    cli
    hlt
    jmp halt

print_string:
    lodsb
    test al, al
    jz .done
    mov ah, 0x0E
    mov bh, 0x00
    mov bl, 0x07
    int 0x10
    jmp print_string
.done:
    ret

detect_memory_map:
    xor ax, ax
    mov es, ax
    mov di, E820_BUFFER
    xor ebx, ebx
    xor bp, bp
    mov word [E820_COUNT], 0
    mov dword [E820_MAGIC], 0
.next:
    mov eax, 0xE820
    mov edx, SMAP_MAGIC
    mov ecx, 24
    mov dword [es:di + 20], 1
    int 0x15
    jc .done
    cmp eax, SMAP_MAGIC
    jne .done
    cmp ecx, 20
    jb .done
    inc bp
    add di, 24
    cmp bp, E820_MAX_ENTRIES
    jae .done
    test ebx, ebx
    jne .next
.done:
    mov [E820_COUNT], bp
    test bp, bp
    jz .return
    mov dword [E820_MAGIC], SMAP_MAGIC
.return:
    ret

gdt_start:
    dq 0x0000000000000000
    dq 0x00CF9A000000FFFF
    dq 0x00CF92000000FFFF
gdt_end:

gdt_descriptor:
    dw gdt_end - gdt_start - 1
    dd gdt_start

CODE_SEL equ 0x08
DATA_SEL equ 0x10

[BITS 32]
protected_mode_entry:
    mov ax, DATA_SEL
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, 0x90000
    jmp KERNEL_ADDR

[BITS 16]
boot_drive db 0
loading_msg db 'SDOSBootLDR Stage-1', 13, 10, 0
disk_error_msg db 'Disk read error.', 13, 10, 0

PAYLOAD_COUNT equ 1
payload_table:
    dw KERNEL_SEG, KERNEL_SECTORS
    dd 1

dap:
    db 0x10
    db 0x00
dap_sector_count dw 0
dap_offset dw 0
dap_segment dw 0
dap_lba_low dd 0
dap_lba_high dd 0

times 440 - ($ - $$) db 0
dd 0 ; Image packager supplies the disk signature used for boot-volume matching.
dw 0
times 64 db 0
dw 0xAA55
