.syntax unified
.cpu arm1176jzf-s
.arm
.section .text.boot,"ax"
.global _start
_start:
    mov r4,r1
    mov r5,r2
    msr cpsr_c,#0xdb
    ldr sp,=0x4000
    msr cpsr_c,#0xd7
    ldr sp,=0x5000
    msr cpsr_c,#0xd3
    ldr sp,=0x8000
    mov r0,#0
    mcr p15,0,r0,c7,c10,4
    mrc p15,0,r1,c1,c0,0
    bic r1,r1,#0x1000
    bic r1,r1,#0x2000
    bic r1,r1,#5
    mcr p15,0,r1,c1,c0,0
    mcr p15,0,r0,c7,c5,0
    mcr p15,0,r0,c7,c6,0
    mcr p15,0,r0,c7,c5,4
    ldr r1,=__bss_start
    ldr r2,=__bss_end
1:  cmp r1,r2
    strlo r0,[r1],#4
    blo 1b
    adr r1,vectors
    mov r2,#64
2:  ldr r3,[r1],#4
    str r3,[r0],#4
    subs r2,r2,#4
    bne 2b
    mov r0,r4
    mov r1,r5
    bl rpi_main
    b rpi_halt
.balign 4
vectors:
    .rept 8
    ldr pc,[pc,#24]
    .endr
    .word _start,undefined,software,prefetch,abort,reserved,reserved,reserved
undefined: mov r0,#1
    b fault
software: mov r0,#2
    b fault
prefetch: mov r0,#3
    b fault
abort: mov r0,#4
    b fault
reserved: mov r0,#5
fault:
    mov r1,lr
    mrs r2,spsr
    bl rpi_exception
    b rpi_halt

.text
.global rpi_enter
rpi_enter:
    mov r12,r0
    mov r0,r1
    mov r1,r2
    mov r2,r3
    mov r3,#0
    mcr p15,0,r3,c7,c10,4
    mcr p15,0,r3,c7,c5,0
    mcr p15,0,r3,c7,c5,4
    bx r12
.section .note.GNU-stack,"",%progbits
