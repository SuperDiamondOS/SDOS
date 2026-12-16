/* CRASHME: deliberately faulting ring 3 app, for testing crash reports and
   SYMLOOK. CRASHME [null|div|ud|stack|thread]; default null. The kernel
   stops only this app and prints a crash report (see README, "Crash
   reports"). With a SYMBOLS=/TERM/TEST/CRASHME.BIN:ON build, the report's
   SYMLOOK line resolves to write_through() below. */
#include "user_api.h"

struct Record { int id; int values[4]; };

static volatile int zero;

__attribute__((noinline)) static void write_through(struct Record* record, int value) {
    record->values[2] = value;  /* faults here when record is null */
}
__attribute__((noinline)) static int divide(int a, int b) { return a / b; }
__attribute__((noinline)) static int recurse(int depth) {
    volatile char pad[512];
    pad[0] = (char)depth;
    return recurse(depth + 1) + pad[0];
}
static void crash_thread(void* arg) {
    (void)arg;
    write_through((struct Record*)(usize)zero, 7);
}

static int same(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

void app_main(const struct KernelApi* api) {
    const char* mode = api->get_command_line ? api->get_command_line() : "";
    while (*mode == ' ') mode++;
    api->print("CRASHME: about to fault (");
    api->print(*mode ? mode : "null");
    api->print(")\n");
    if (same(mode, "div")) {
        api->print(divide(1, zero) ? "" : "");
    } else if (same(mode, "ud")) {
        __asm__ volatile("ud2");
    } else if (same(mode, "stack")) {
        (void)recurse(0);
    } else if (same(mode, "thread")) {
        int id = api->thread_create ? api->thread_create(crash_thread, 0, 0) : -1;
        if (id < 0) { api->print("CRASHME: thread_create failed\n"); return; }
        api->thread_join(id, 5000);
        api->print("CRASHME: main thread still running after the thread crashed\n");
        return;
    } else {
        write_through((struct Record*)(usize)zero, 42);
    }
    api->print("CRASHME: did not fault?\n");
}
