/* Private interpreter stack. The caller's stack and ABI-preserved registers
   remain live while kernel yields/context switches occur in host callbacks. */
.text
.globl web_stack_enter
#if defined(__x86_64__)
.type web_stack_enter,@function
web_stack_enter:
    push %r12
    mov %rsp,%r12
    mov %rdi,%rax
    mov %rdx,%rsp
    and $-16,%rsp
    mov %rsi,%rdi
    call *%rax
    mov %r12,%rsp
    pop %r12
    ret
#elif defined(__i386__)
.type web_stack_enter,@function
web_stack_enter:
    push %ebp
    mov %esp,%ebp
    mov 8(%ebp),%eax
    mov 12(%ebp),%ecx
    mov 16(%ebp),%esp
    and $-16,%esp
    sub $12,%esp
    push %ecx
    call *%eax
    mov %ebp,%esp
    pop %ebp
    ret
#elif defined(__arm__)
.syntax unified
.type web_stack_enter,%function
web_stack_enter:
    push {r4,lr}
    mov r4,sp
    bic r2,r2,#7
    mov sp,r2
    mov r3,r0
    mov r0,r1
    blx r3
    mov sp,r4
    pop {r4,pc}
#endif
#if defined(__arm__)
.section .note.GNU-stack,"",%progbits
#else
.section .note.GNU-stack,"",@progbits
#endif
