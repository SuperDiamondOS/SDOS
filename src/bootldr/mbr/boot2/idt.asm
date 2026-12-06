[BITS 32]

extern stage1_fault_handler
global stage1_isr_ptrs

%macro ISR_NOERR 1
stage1_isr%1:
    push dword 0
    push dword %1
    jmp stage1_isr_common
%endmacro

%macro ISR_ERR 1
stage1_isr%1:
    push dword %1
    jmp stage1_isr_common
%endmacro

ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_NOERR 21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_NOERR 29
ISR_ERR   30
ISR_NOERR 31

stage1_isr_common:
    push esp
    call stage1_fault_handler
    add esp, 4
.hang:
    cli
    hlt
    jmp .hang

stage1_isr_ptrs:
    dd stage1_isr0, stage1_isr1, stage1_isr2, stage1_isr3
    dd stage1_isr4, stage1_isr5, stage1_isr6, stage1_isr7
    dd stage1_isr8, stage1_isr9, stage1_isr10, stage1_isr11
    dd stage1_isr12, stage1_isr13, stage1_isr14, stage1_isr15
    dd stage1_isr16, stage1_isr17, stage1_isr18, stage1_isr19
    dd stage1_isr20, stage1_isr21, stage1_isr22, stage1_isr23
    dd stage1_isr24, stage1_isr25, stage1_isr26, stage1_isr27
    dd stage1_isr28, stage1_isr29, stage1_isr30, stage1_isr31

section .note.GNU-stack noalloc noexec nowrite progbits
