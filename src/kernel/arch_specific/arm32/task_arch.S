.syntax unified
#ifdef SDOS_RPI1
.cpu arm1176jzf-s
#else
.cpu cortex-a15
#endif
.arm
.text
.global switch_stack
.type switch_stack,%function
switch_stack:
    push {r4-r12,lr}
    str sp,[r0]
    mov sp,r1
    pop {r4-r12,pc}
.size switch_stack,.-switch_stack

.global task_arch_begin
.type task_arch_begin,%function
task_arch_begin:
    cpsie i
    blx r4
    bl task_finish
1:  b 1b
.size task_arch_begin,.-task_arch_begin

.balign 32
.global arm_vectors
arm_vectors:
    b .
    b .
    b .
    b .
    b .
    b .
    b arm_irq_entry
    b .
.global arm_irq_entry
arm_irq_entry:
    sub lr,lr,#4
    /* Keep the interrupt frame on the interrupted task's SVC stack, not a
       shared IRQ stack: task_yield may switch away before this IRQ returns. */
    srsdb sp!,#0x13
    cps #0x13
    push {r0-r12,lr}
    mov r4,sp
    bic sp,sp,#7
    bl arm_timer_irq
    mov sp,r4
    pop {r0-r12,lr}
    rfeia sp!
.section .note.GNU-stack,"",%progbits
