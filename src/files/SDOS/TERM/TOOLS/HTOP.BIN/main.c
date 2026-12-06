#include "user_api.h"
#include "task_model.h"

#define VISIBLE_ROWS 12
static struct TaskModel model;
static char frame[4096];
static usize length;

static void text(const char* s) {
    while (*s && length + 1 < sizeof(frame)) frame[length++] = *s++;
    frame[length] = 0;
}
static void number(usize value) {
    char s[24];
    task_number(s, value);
    text(s);
}
static void field(const char* s, int width) {
    int n = 0;
    while (s[n] && n < width) {
        char c[] = {s[n++], 0};
        text(c);
    }
    while (n++ < width) text(" ");
}
static void draw(int top, usize baseline, usize peak, u32 now) {
    length = 0;
    text("HTOP  Q/Esc quit | R baseline | Up/Down scroll\n");
    if (model.usage_valid) {
        text("Heap KiB used "); number(model.usage.heap_used / 1024);
        text(" / "); number(model.usage.heap_total / 1024);
        text(" free "); number(model.usage.heap_free / 1024);
        text("\nLargest free KiB "); number(model.usage.heap_largest_free / 1024);
        text("  allocs "); number(model.usage.allocations);
        text("\nDelta KiB ");
        if (model.usage.heap_used >= baseline) {
            text("+"); number((model.usage.heap_used - baseline) / 1024);
        } else {
            text("-"); number((baseline - model.usage.heap_used) / 1024);
        }
        text("  peak "); number(peak / 1024);
        text("  uptime s "); number(now / 1000); text("\n");
    } else text("Heap accounting unavailable\n");
    text("PID    CPU%    OWN KiB  STACK   IMAGE   NAME\n");
    for (int i = top; i < model.count && i < top + VISIBLE_ROWS; i++) {
        struct TaskRow* row = &model.rows[i];
        char s[24];
        task_number(s, row->pid); field(s, 7);
        if (row->cpu_valid) task_cpu_text(s, row->cpu_permille);
        else {s[0] = '-'; s[1] = '-'; s[2] = 0;}
        field(s, 8);
        if (row->usage_valid) {
            task_number(s, row->usage.heap_owned_bytes / 1024); field(s, 9);
            task_number(s, row->usage.stack_reserved_bytes / 1024); field(s, 8);
            task_number(s, row->usage.image_reserved_bytes / 1024); field(s, 8);
        } else text("--       --      --      ");
        field(task_name(row->path), 18); text("\n");
    }
    text("Processes "); number(model.count);
    if (model.truncated) text("+ (out of memory)");
    text("  first row "); number(model.count ? (usize)top + 1 : 0);
    text("\nOWN = API allocations, not RSS. Heap != all RAM.\n");
    text("STACK/IMAGE = KiB reserved, not live stack use.\n");
}

void app_main(const struct KernelApi* api) {
    if (!api || !api->print) return;
    if (!api->system_usage || !api->proc_list || !api->read_char_nonblock ||
        !api->uptime_ms || !api->clear || !api->yield) {
        api->print("HTOP: monitoring APIs unavailable.\n");
        return;
    }
    const char* args = api->get_command_line ? api->get_command_line() : "";
    u32 interval = 1000, last = 0;
    int requested;
    if (args && *task_space(args)) {
        if (!task_parse_pid(args, &requested) || requested < 100 || requested > 10000) {
            api->print("Usage: HTOP [refresh-ms: 100..10000]\n");
            return;
        }
        interval = (u32)requested;
    }
    model.count = model.selected = model.confirm_pid = 0;
    int force = 1, top = 0, baseline_valid = 0;
    usize baseline = 0, peak = 0;
    for (;;) {
        char key = api->read_char_nonblock();
        if (key == 27 || key == 'q' || key == 'Q') break;
        if (key == 'r' || key == 'R') {baseline_valid = 0; force = 1;}
        if (key == KEY_DOWN && top + VISIBLE_ROWS < model.count) {top++; force = 1;}
        if (key == KEY_UP && top > 0) {top--; force = 1;}
        u32 now = api->uptime_ms();
        if (force || (u32)(now - last) >= interval) {
            last = now; force = 0;
            task_refresh(&model, api);
            if (model.usage_valid) {
                if (!baseline_valid) {baseline = peak = model.usage.heap_used; baseline_valid = 1;}
                if (model.usage.heap_used > peak) peak = model.usage.heap_used;
            }
            int max_top = model.count - VISIBLE_ROWS;
            if (max_top < 0) max_top = 0;
            if (top > max_top) top = max_top;
            draw(top, baseline, peak, now);
            api->clear();
            api->print(frame);
        }
        api->yield();
    }
    api->clear();
    task_model_release(&model,api);
    api->print("HTOP closed.\n");
}
