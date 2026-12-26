/* DRIVER: list the loaded hardware drivers, reset one that misbehaves, switch one off and on.

     DRIVER [LIST]
     DRIVER RESET <name or path>      e.g. DRIVER RESET QCA8172
     DRIVER DISABLE | ENABLE | TOGGLE <name or path>      e.g. DRIVER DISABLE HDA */
#include "user_api.h"
#include "driver_api.h"

static const struct KernelApi* k;
static char up(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }
static int equal(const char* a, const char* b) {
    while (*a && up(*a) == up(*b)) { a++; b++; }
    return up(*a) == up(*b);
}
static const char* word(const char* s, char* out, usize max) {
    usize n = 0;
    while (*s == ' ') s++;
    while (*s && *s != ' ') { if (n + 1 < max) out[n++] = *s; s++; }
    out[n] = 0;
    return s;
}
/* /SDOS/DRIVERS/AUDIO/HDA.LIB: HDA */
static void short_name(const char* path, char* out, usize max) {
    usize n = 0;
    const char* base = path;
    for (const char* s = path; *s; s++) if (*s == '/') base = s + 1;
    while (base[n] && base[n] != '.' && n + 1 < max) { out[n] = base[n]; n++; }
    out[n] = 0;
}
static int get(u32 index, struct DriverRequest* r) {
    *r = (struct DriverRequest){0};
    r->size = sizeof(*r); r->index = index;
    return k->driver_control(DRIVER_LIST, r, sizeof(*r));
}
static void list(void) {
    struct DriverRequest r;
    char name[32];
    k->print("NAME         STATE  RESET  FILE\n");
    for (u32 i = 0; !get(i, &r); i++) {
        usize n = 0;
        short_name(r.path, name, sizeof(name));
        k->print(name);
        while (name[n]) n++;
        for (; n < 13; n++) k->put_char(' ');
        k->print(r.flags & DRIVER_IS_OFF ? "off    " : "on     ");
        k->print(r.flags & DRIVER_CAN_RESET ? "yes    " : "no     ");
        k->print(r.path); k->put_char('\n');
    }
}
static void change(u32 operation, const char* wanted) {
    struct DriverRequest r;
    char name[32], path[sizeof(r.path)];
    u32 found = 0, flags = 0;
    for (u32 i = 0; !get(i, &r); i++) {
        short_name(r.path, name, sizeof(name));
        if (!equal(wanted, r.path) && !equal(wanted, name)) continue;
        for (usize j = 0; j < sizeof(path); j++) path[j] = r.path[j];
        flags = r.flags; found++;
    }
    if (found > 1) { k->print("DRIVER: several drivers have this name; give the file, as DRIVER LIST shows it.\n"); return; }
    if (!found) { k->print("DRIVER: no such driver is loaded. DRIVER LIST shows them.\n"); return; }
    r = (struct DriverRequest){0};
    r.size = sizeof(r);
    for (usize j = 0; j < sizeof(path); j++) r.path[j] = path[j];
    if (!operation) operation = flags & DRIVER_IS_OFF ? DRIVER_ENABLE : DRIVER_DISABLE;
    k->print(operation == DRIVER_RESET ? "Resetting " : operation == DRIVER_DISABLE ? "Disabling " : "Enabling ");
    k->print(path); k->print("...\n");
    int rc = k->driver_control(operation, &r, sizeof(r));
    if (rc == 0) k->print(operation == DRIVER_RESET ? "The driver is running again" : operation == DRIVER_DISABLE ?
        "The driver is off, also after a restart, until DRIVER ENABLE" : "The driver is on");
    else if (rc == DRIVER_PERMISSION) k->print("DRIVER: administrators only");
    else if (rc == DRIVER_UNSUPPORTED) k->print("DRIVER: this driver cannot be stopped while SDOS runs");
    else if (rc == DRIVER_BUSY) k->print("DRIVER: in use by Wi-Fi, a hotspot or the router; stop that first");
    else if (rc == DRIVER_NOT_STARTED) k->print(operation == DRIVER_ENABLE ? "DRIVER: the device did not start" : "DRIVER: the device was stopped but did not start again");
    else if (rc == DRIVER_OFF) k->print("DRIVER: it is disabled; DRIVER ENABLE starts it");
    else if (rc == DRIVER_LIMIT) k->print("DRIVER: too many drivers are disabled");
    else k->print("DRIVER: it failed");
    if (r.status[0]) { k->print(": "); k->print(r.status); }
    k->print(".\n");
}
void app_main(const struct KernelApi* api) {
    char command[16], name[128];
    k = api;
    if (!k->driver_control) { k->print("DRIVER: not available in this SDOS kernel.\n"); return; }
    const char* rest = word(k->get_command_line ? k->get_command_line() : "", command, sizeof(command));
    rest = word(rest, name, sizeof(name));
    if (!command[0] || (equal(command, "LIST") && !name[0])) list();
    else if (equal(command, "RESET") && name[0]) change(DRIVER_RESET, name);
    else if (equal(command, "DISABLE") && name[0]) change(DRIVER_DISABLE, name);
    else if (equal(command, "ENABLE") && name[0]) change(DRIVER_ENABLE, name);
    else if (equal(command, "TOGGLE") && name[0]) change(0, name);
    else k->print("Usage: DRIVER [LIST]\n       DRIVER RESET <name>     stop a driver and start it again\n"
                  "       DRIVER DISABLE <name>   switch it off, also after restarts\n"
                  "       DRIVER ENABLE <name>    switch it on again\n       DRIVER TOGGLE <name>    whichever it is not\n");
}
