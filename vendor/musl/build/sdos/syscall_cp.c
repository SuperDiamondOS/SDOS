/* SDOS: cancellation points. A thread is cancelled before the call, not
   during it: there are no signals that could interrupt one. */
#include "pthread_impl.h"
#include "syscall.h"
hidden long __cancel(void);
hidden const char __cp_begin[1] = {0}, __cp_end[1] = {0}, __cp_cancel[1] = {0};
hidden long __syscall_cp_asm(volatile void *cancel, syscall_arg_t n, syscall_arg_t a, syscall_arg_t b,
                             syscall_arg_t c, syscall_arg_t d, syscall_arg_t e, syscall_arg_t f)
{
	if (*(volatile int *)cancel) return __cancel();
	return __sdos_syscall(n, a, b, c, d, e, f);
}
