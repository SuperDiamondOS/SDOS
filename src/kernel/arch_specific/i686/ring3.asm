[BITS 32]
; CPL 3 entry/exit, the int 0x80 gate and CPL-3-aware fault vectors for i686
; (see src/kernel/core/ring3/ring3.c). GDT: 0x08/0x10 kernel code/data,
; 0x18/0x20 user code/data, 0x28 TSS.
section .text
global ring3_enter
global ring3_leave
global ring0_enter
extern ring0_fault_check
global ring3_int80_entry
global ring3_fault_stubs
extern ring3_activate
extern ring3_syscall32
extern ring3_fault
extern paging_fault
extern ring3_old_fault_handlers

%define USER_CS (0x18 | 3)
%define USER_DS (0x20 | 3)

; usize ring3_enter(usize entry, usize api, usize user_sp, struct Ring3Frame* frame)
ring3_enter:
    push ebp
    push ebx
    push esi
    push edi
    pushfd
    cli
    mov ecx, [esp + 36]         ; frame
    mov [ecx], esp              ; frame->saved_sp
    mov eax, esp
    and eax, -16
    mov [ecx + 4], eax          ; frame->kstack_top
    mov esi, [esp + 24]         ; entry
    mov edi, [esp + 32]         ; user stack (exit stub, api already stored)
    push ecx
    call ring3_activate
    add esp, 4
    mov ax, USER_DS
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    push dword USER_DS
    push edi
    push dword 0x202            ; IF=1, IOPL=0
    push dword USER_CS
    push esi
    xor eax, eax
    xor ebx, ebx
    xor ecx, ecx
    xor edx, edx
    xor esi, esi
    xor edi, edi
    xor ebp, ebp
    iretd

; void ring3_leave(struct Ring3Frame* frame, usize code)
ring3_leave:
    cli
    mov eax, [esp + 8]
    mov ecx, [esp + 4]
    mov dx, 0x10
    mov ds, dx
    mov es, dx
    mov fs, dx
    mov gs, dx
    mov esp, [ecx]
    popfd
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret

; usize ring0_enter(usize entry, usize arg, struct Ring3Frame* frame)
ring0_enter:
    push ebp
    push ebx
    push esi
    push edi
    pushfd
    mov ecx, [esp + 32]         ; frame
    mov [ecx], esp              ; frame->saved_sp
    mov eax, [esp + 24]         ; entry
    push dword [esp + 28]       ; arg
    call eax
    add esp, 4
    popfd
    pop edi
    pop esi
    pop ebx
    pop ebp
    xor eax, eax
    ret

; int 0x80 (DPL 3 interrupt gate): eax=number, arguments on the user stack.
ring3_int80_entry:
    push ebp
    push edi
    push esi
    push edx
    push ecx
    push ebx
    push eax
    push ds
    push es
    push fs
    push gs
    mov bx, 0x10
    mov ds, bx
    mov es, bx
    mov fs, bx
    mov gs, bx
    mov ebx, esp
    sti
    push ebx
    call ring3_syscall32
    add esp, 4
    cli
    mov [ebx + 16], eax         ; returned in the caller's eax:edx
    mov [ebx + 28], edx
    pop gs
    pop fs
    pop es
    pop ds
    pop eax
    pop ebx
    pop ecx
    pop edx
    pop esi
    pop edi
    pop ebp
    iretd

; Faults from CPL 3 stop only the app. CPL 0 faults first ask
; ring0_fault_check (a guarded ring 0 app faulting in its own code is stopped
; there); otherwise the original (BOOT2) handlers run, so kernel fault
; reports are unchanged.
%macro R3FAULT 2
r3fault_%1:
%if %2
    test byte [esp + 8], 3
%else
    test byte [esp + 4], 3
%endif
    jnz %%user
%if %2 == 0
    push dword 0
%endif
    push dword %1
    pushad                      ; edi esi ebp esp ebx edx ecx eax
    mov ebp, esp
    lea eax, [ebp + 52]         ; esp before the fault (vector, error, eip, cs, eflags)
    push ebp                    ; regs
    push eax                    ; sp
    push dword [ebp + 36]       ; error
    push dword [ebp + 40]       ; eip
    push dword %1               ; vector
    call ring0_fault_check      ; returns only when not recoverable
    add esp, 20
    popad
%if %2 == 0
    add esp, 8
%else
    add esp, 4
%endif
    jmp [ring3_old_fault_handlers + %1 * 4]
%%user:
%if %2 == 0
    push dword 0
%endif
    push dword %1
    jmp r3fault_common
%endmacro

R3FAULT 0, 0
R3FAULT 1, 0
R3FAULT 2, 0
R3FAULT 3, 0
R3FAULT 4, 0
R3FAULT 5, 0
R3FAULT 6, 0
R3FAULT 7, 0
R3FAULT 8, 1
R3FAULT 9, 0
R3FAULT 10, 1
R3FAULT 11, 1
R3FAULT 12, 1
R3FAULT 13, 1
R3FAULT 14, 1
R3FAULT 15, 0
R3FAULT 16, 0
R3FAULT 17, 1
R3FAULT 18, 0
R3FAULT 19, 0
R3FAULT 20, 0
R3FAULT 21, 0
R3FAULT 22, 0
R3FAULT 23, 0
R3FAULT 24, 0
R3FAULT 25, 0
R3FAULT 26, 0
R3FAULT 27, 0
R3FAULT 28, 0
R3FAULT 29, 0
R3FAULT 30, 1
R3FAULT 31, 0

; [esp]=vector, [esp+4]=error, [esp+8]=eip, [esp+12]=cs, [esp+16]=eflags,
; [esp+20]=user esp, [esp+24]=ss (always a CPL 3 frame here)
r3fault_common:
    pushad                      ; user registers for the crash report
    mov edi, ds
    mov ebp, es
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    cmp dword [esp + 32], 14
    jne .report
    mov eax, cr2                ; a page of its own that its tables do not show yet (views.h)?
    push dword [esp + 36]
    push eax
    cld
    call paging_fault
    add esp, 8
    test eax, eax
    jz .report
    mov ds, edi
    mov es, ebp
    popad
    add esp, 8                  ; vector, error
    iretd
.report:
    mov esi, esp                ; regs: edi esi ebp esp ebx edx ecx eax
    mov eax, [esp + 32]
    mov ecx, [esp + 36]
    mov edx, [esp + 40]
    mov ebx, [esp + 52]
    push esi                    ; regs
    push ebx                    ; user esp
    push ecx                    ; error
    push edx                    ; eip
    push eax                    ; vector
    call ring3_fault            ; does not return
.hang:
    cli
    hlt
    jmp .hang

section .rodata
align 4
ring3_fault_stubs:
%assign n 0
%rep 32
    dd r3fault_%+n
%assign n n+1
%endrep
section .note.GNU-stack noalloc noexec nowrite progbits
