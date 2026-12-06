; Entered only before protected mode. No runtime BIOS bridge is installed.
%ifndef BOOT_VIDEO
%define BOOT_VIDEO 2
%endif
%ifndef BOOT_VIDEO_WIDTH
%define BOOT_VIDEO_WIDTH 640
%endif
%ifndef BOOT_VIDEO_HEIGHT
%define BOOT_VIDEO_HEIGHT 480
%endif
%define FBINFO 0x0f00
%define VBEINFO 0x1000
%define MODEINFO 0x1200

setup_boot_video:
    xor ax,ax
    mov ds,ax
    mov es,ax
    mov dword [FBINFO],0
%if BOOT_VIDEO = 0
    ret
%endif
%if BOOT_VIDEO = 2
    ; Only enable automatically on the tested Haswell mobile VGA function.
    mov dx,0xcf8
    mov eax,0x80001000
    out dx,eax
    mov dx,0xcfc
    in eax,dx
    cmp eax,0x04168086
    jne .done
%endif
    mov di,0x5000
    mov cx,4096
    rep stosw
    mov ax,0x1130
    mov bh,6
    int 0x10
    push es
    pop ds
    mov si,bp
    xor ax,ax
    mov es,ax
    mov di,0x5000
    mov dx,256
.glyph:
    mov cx,16
    rep movsb
    add di,16
    dec dx
    jnz .glyph
    mov ds,ax
    mov di,VBEINFO
    mov cx,256
    rep stosw
    mov dword [VBEINFO],'VBE2'
    mov ax,0x4f00
    mov di,VBEINFO
    int 0x10
    cmp ax,0x004f
    jne .done
    cmp word [VBEINFO+4],0x0200
    jb .done
    mov si,[VBEINFO+14]
    mov ax,[VBEINFO+16]
    mov fs,ax
    mov bp,512
.mode:
    dec bp
    jz .done
    mov cx,[fs:si]
    add si,2
    cmp cx,0xffff
    je .done
    mov [cs:video_mode-$$],cx
    push si
    push bp
    push fs
    push ds
    xor ax,ax
    mov es,ax
    mov di,MODEINFO
    mov ax,0x4f01
    int 0x10
    pop ds
    pop fs
    pop bp
    pop si
    cmp ax,0x004f
    jne .mode
    mov ax,[MODEINFO]
    and ax,0x99
    cmp ax,0x99
    jne .mode
    cmp word [MODEINFO+18],BOOT_VIDEO_WIDTH
    jne .mode
    cmp word [MODEINFO+20],BOOT_VIDEO_HEIGHT
    jne .mode
    cmp byte [MODEINFO+25],32
    jne .mode
    cmp byte [MODEINFO+27],6
    jne .mode
    cmp dword [MODEINFO+40],0x1000000
    jb .mode
    mov bx,31
    mov ax,[MODEINFO+16]
    cmp word [VBEINFO+4],0x0300
    jb .layout
    mov bx,54
    mov ax,[MODEINFO+50]
.layout:
    cmp ax,BOOT_VIDEO_WIDTH*4
    jb .mode
    cmp ax,16384
    ja .mode
    cmp byte [MODEINFO+bx],8
    jne .mode
    cmp byte [MODEINFO+bx+2],8
    jne .mode
    cmp byte [MODEINFO+bx+4],8
    jne .mode
    movzx eax,ax
    mov [FBINFO+16],eax
    mov al,[MODEINFO+bx+1]
    mov [FBINFO+20],al
    mov al,[MODEINFO+bx+3]
    mov [FBINFO+21],al
    mov al,[MODEINFO+bx+5]
    mov [FBINFO+22],al
    mov byte [FBINFO+23],32
    mov eax,[MODEINFO+40]
    mov [FBINFO+4],eax
    mov dword [FBINFO+8],BOOT_VIDEO_WIDTH
    mov dword [FBINFO+12],BOOT_VIDEO_HEIGHT
    mov dword [FBINFO+24],1
    mov dword [FBINFO+28],0x5000
    mov dword [FBINFO+32],1
    mov bx,[cs:video_mode-$$]
    or bx,0x4000
    mov ax,0x4f02
    int 0x10
    cmp ax,0x004f
    jne .failed
    xor ax,ax
    mov ds,ax
    mov dword [FBINFO],0x42464453
    ret
.failed:
    mov ax,3
    int 0x10
.done:
    xor ax,ax
    mov ds,ax
    mov es,ax
    ret
video_mode: dw 0
