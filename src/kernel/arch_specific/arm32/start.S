.syntax unified
.cpu cortex-a15
.arm
.section .text.boot,"ax"
.global _start
_start:
    cpsid if
    ldr sp, =0x40800000
    mov r4, r2
    ldr r0, =__bss_start
    ldr r1, =__bss_end
    mov r2, #0
1:  cmp r0, r1
    strlo r2, [r0], #4
    blo 1b
    mov r0, r4
    bl arm_main
2:  wfi
    b 2b
