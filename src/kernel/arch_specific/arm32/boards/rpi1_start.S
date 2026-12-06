.syntax unified
.cpu arm1176jzf-s
.arm
.section .text.boot,"ax"
.global _start
_start:
    cpsid if
    mov r4,r0
    ldr sp,=0x00800000
    ldr r0,=__bss_start
    ldr r1,=__bss_end
    mov r2,#0
1:  cmp r0,r1
    strlo r2,[r0],#4
    blo 1b
    mov r0,r4
    bl arm_main
2:  b 2b
.section .note.GNU-stack,"",%progbits
