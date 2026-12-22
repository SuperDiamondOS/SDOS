#include "user_api.h"

static char upper(char c) {
    if (c >= 'a' && c <= 'z') return (char)(c - ('a' - 'A'));
    return c;
}

static const char* skip_spaces(const char* text) {
    while (text && (*text == ' ' || *text == '\t')) text++;
    return text;
}

static int command_is(const char* text, const char* wanted) {
    text = skip_spaces(text);
    while (*wanted && *text && upper(*text) == upper(*wanted)) {
        text++;
        wanted++;
    }
    text = skip_spaces(text);
    return *wanted == 0 && *text == 0;
}

static void usage(const struct KernelApi* api) {
    api->print("Usage: POWER REBOOT|SEMIREBOOT|SHUTDOWN|SUSPEND|HIBERNATE\n"
               "SEMIREBOOT clears memory and starts SDOS again from the boot sector without\n"
               "resetting the hardware. SEMIREBOOT FORCE skips the kernel/module check.\n");
}

void app_main(const struct KernelApi* api) {
    const char* command;
    if (!api || !api->print) return;
    command = api->get_command_line ? api->get_command_line() : "";
    if (command_is(command, "REBOOT")) {
        if (api->power_reboot) api->power_reboot();
        else api->print("POWER REBOOT unavailable.\n");
    } else if (command_is(command, "SEMIREBOOT") || command_is(command, "SEMIREBOOT FORCE")) {
        if (!api->power_semireboot) api->print("POWER SEMIREBOOT unavailable.\n");
        else (void)api->power_semireboot(command_is(command, "SEMIREBOOT") ? 0U : SEMIREBOOT_ANY_BUILD);
    } else if (command_is(command, "SHUTDOWN")) {
        if (api->power_shutdown) api->power_shutdown();
        else api->print("POWER SHUTDOWN unavailable.\n");
    } else if (command_is(command, "SUSPEND")) {
        if (api->power_suspend) api->power_suspend();
        else api->print("POWER SUSPEND unavailable.\n");
    } else if (command_is(command, "HIBERNATE")) {
        if (api->power_hibernate) api->power_hibernate();
        else api->print("POWER HIBERNATE unavailable.\n");
    } else {
        usage(api);
    }
}
