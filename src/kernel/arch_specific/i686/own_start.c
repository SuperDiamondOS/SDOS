#include "own_start.h"
#include "terminal.h"
#include "kernel_api.h"

/* BOOT2 and the 32-bit UEFI loader stay in memory and lend the kernel their text output and their
   fault screen. The 64-bit UEFI loader cannot: its code is of another kind. Then the kernel uses
   its own, and this table of interrupts, which ring3.c and task.c take over as they do BOOT2's. */
struct Frame { u32 vector, error, eip, cs, eflags; };
struct Gate { u16 low, selector; u8 zero, flags; u16 high; } __attribute__((packed));
static struct Gate gates[256];
extern void* stage1_isr_ptrs[32];       /* bootldr/mbr/boot2/idt.asm */

static void hex(const char* name, u32 value) {
    terminal_print(name);
    for (int shift = 28; shift >= 0; shift -= 4) terminal_put_char("0123456789ABCDEF"[value >> shift & 15U]);
    terminal_print("\n");
}
void stage1_fault_handler(const struct Frame* f) {
    u32 cr2; __asm__ volatile("mov %%cr2,%0" : "=r"(cr2));
    terminal_set_color(0x1f); terminal_clear();
    terminal_print("SDOS_CPU_EXCEPTION\n\n");
    hex("Vector: ", f->vector); hex("Error:  ", f->error); hex("EIP:    ", f->eip); hex("CS:     ", f->cs); hex("EFLAGS: ", f->eflags); hex("CR2:    ", cr2);
    terminal_print("\nThe kernel has stopped.\n");
    for (;;) __asm__ volatile("cli; hlt");
}
const struct KernelExtApi* own_start(const struct KernelExtApi* api) {
    static struct KernelExtApi own;
    if (api->print) return api;
    for (u32 i = 0; i < 256U; i++) {
        u32 at = (u32)stage1_isr_ptrs[i < 32U ? i : 31U];
        gates[i] = (struct Gate){(u16)at, 0x08, 0, 0x8e, (u16)(at >> 16)};
    }
    struct { u16 size; u32 base; } __attribute__((packed)) table = {sizeof(gates) - 1U, (u32)gates};
    __asm__ volatile("lidt %0" : : "m"(table));
    terminal_init();
    own = *api;
    own.print = terminal_print; own.put_char = terminal_put_char; own.clear = terminal_clear;
    own.set_color = terminal_set_color; own.power_shutdown = kernel_api_power_shutdown;
    return &own;
}
