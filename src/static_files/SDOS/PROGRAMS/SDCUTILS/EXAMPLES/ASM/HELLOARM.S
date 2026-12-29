/* Hello world in arm32 assembly (GNU syntax). On an arm32 image:
     SDCASM /SDOS/PROGRAMS/SDCUTILS/EXAMPLES/ASM/HELLOARM.S
   elsewhere add --target=arm32. It writes HELLOARM.BIN to the current folder.
   The kernel calls _start(struct KernelApi* api): api is in r0. */
    .text
    .global _start
_start:
    push {r4, r5, r6, lr}
    mov r4, r0                  @ r4 = KernelApi*
    ldr r0, =message
    ldr r3, [r4, #API_print]
    blx r3
    mov r5, #5
    ldr r6, =count_text
1:  add r1, r5, #'0'            @ print "5 4 3 2 1"
    strb r1, [r6]
    mov r0, r6
    ldr r3, [r4, #API_print]
    blx r3
    subs r5, r5, #1
    bne 1b
    ldr r0, =newline
    ldr r3, [r4, #API_print]
    blx r3
    pop {r4, r5, r6, pc}

    .data
message:    .asciz "Hello from assembly on SDOS!\n"
count_text: .asciz "0 "
newline:    .asciz "\n"
