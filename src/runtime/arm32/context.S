.syntax unified
.arm
.text
.global sdos_context_save
.type sdos_context_save,%function
sdos_context_save:
    stmia r0,{r4-r11,sp,lr}
    mov r0,#0
    bx lr
.size sdos_context_save,.-sdos_context_save
.global sdos_context_restore
.type sdos_context_restore,%function
sdos_context_restore:
    ldmia r0,{r4-r11,sp,lr}
    mov r0,r1
    cmp r0,#0
    moveq r0,#1
    bx lr
.size sdos_context_restore,.-sdos_context_restore
.section .note.GNU-stack,"",%progbits
