#include "../EZBOOT.BIN/ezboot.h"

#define MANAGER_PATH "/SDOS/EZBOOT/SVCMNGR.BIN"
#define MANAGER_CLI_PATH "/SDOS/TERM/TOOLS/SVCMNGR.BIN"
#define SERVICE_HOME "/data/svchome/"

static usize text_length(const char* s) {
    usize n = 0;
    while (s[n]) n++;
    return n;
}

static int equal_fold(const char* a, const char* b) {
    while (*a && *b) {
        char x = *a++, y = *b++;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return *a == *b;
}

static void number(const struct KernelApi* a, u32 n) {
    char text[11];
    usize i = sizeof(text) - 1;
    text[i] = 0;
    do { text[--i] = (char)('0' + n % 10); n /= 10; } while (n);
    a->print(text + i);
}

static int account(const struct KernelApi* a, const char* name,
                   struct UserInfo* out) {
    struct UserRequest r = {0};
    for (; !a->user_control(USER_LIST, &r, out, sizeof(*out)); r.index++)
        if (ez_equal(out->name, name)) return 0;
    return -1;
}

static int folder_valid(const char* folder) {
    usize n = 0;
    for (; n < FS_NAME_MAX && folder[n]; n++) {
        char c = folder[n];
        if (c >= 'A' && c <= 'Z') c += 32;
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-')) return 0;
    }
    return n > 0 && n < FS_NAME_MAX;
}

static int service_name(char out[32], const char* folder) {
    if (!folder_valid(folder) || text_length(folder) > 23) return -1;
    ez_copy(out, "service_", 32);
    usize n = 0;
    for (; folder[n]; n++) {
        char c = folder[n];
        out[8 + n] = c >= 'A' && c <= 'Z' ? c + 32 : c;
    }
    out[8 + n] = 0;
    return 0;
}

static int is_manager(const struct KernelApi* a, const struct ProcessInfo* p) {
    if (p->state == PROC_STATE_EXITED ||
        (!equal_fold(p->path, MANAGER_PATH) && !equal_fold(p->path, MANAGER_CLI_PATH)) ||
        (*p->args && !ez_equal(p->args, "--boot"))) return 0;
    struct UserRequest r = {.pid = p->pid};
    struct UserInfo u;
    return !a->user_control(USER_PROCESS, &r, &u, sizeof(u)) && u.uid == 0;
}

static int existing_manager(const struct KernelApi* a, int self) {
    struct ProcessInfo p;
    for (usize i = 0; a->proc_list(i, &p) > 0; i++) {
        /* The older PID wins even if two boot launches have not run yet. */
        if (p.pid > 0 && p.pid < self && is_manager(a, &p)) return p.pid;
    }
    return 0;
}

static void status(const struct KernelApi* a, int self) {
    struct ProcessInfo manager, child;
    int found = 0;
    for (usize i = 0; a->proc_list(i, &manager) > 0; i++) {
        if (manager.pid == self || !is_manager(a, &manager)) continue;
        found = 1;
        a->print("SVCMNGR PID="); number(a, (u32)manager.pid);
        a->print(" (direct service children)\n");
        for (usize j = 0; a->proc_list(j, &child) > 0; j++) {
            if (child.ppid != manager.pid || child.state == PROC_STATE_EXITED) continue;
            a->print("  PID="); number(a, (u32)child.pid);
            a->print(child.state == PROC_STATE_RUNNING ? " running " : " ready ");
            a->print(child.path); a->print("\n");
        }
    }
    if (!found) a->print("SVCMNGR: no running manager.\n");
}

static int start_service(const struct KernelApi* a, const char* root, const char* folder) {
    char path[384];
    char raw[2048], binary[256], run_as[32], args[256];
    usize n = text_length(root) + 1;
    if (!folder_valid(folder)) return -1;
    ez_copy(path, root, sizeof(path));
    path[n - 1] = '/';
    usize folder_size = text_length(folder);
    if (n + folder_size + sizeof("/service.json") > sizeof(path)) return -1;
    ez_copy(path + n, folder, sizeof(path) - n);
    n += folder_size;
    ez_copy(path + n, "/service.json", sizeof(path) - n);
    usize bytes = 0;
    if (a->fs_read_file(path, raw, sizeof(raw) - 1, &bytes) ||
        bytes >= sizeof(raw) - 1) return -1;
    for (usize i = 0; i < bytes; i++) if (!raw[i]) return -1;
    raw[bytes] = 0;
    if (ez_json_string(raw, "BIN_PATH", binary, sizeof(binary)) != 1 ||
        binary[0] != '/' || text_length(binary) >= PROC_PATH_MAX ||
        !a->fs_is_file(binary)) return -1;
    int has_user = ez_json_string(raw, "RUN_AS", run_as, sizeof(run_as));
    if (has_user < 0 || ez_json_string(raw, "ARGS", args, sizeof(args)) < 0) return -1;

    struct UserInfo user;
    if (!has_user) {
        struct UserHomeRequest r = {.size = sizeof(r)};
        if (service_name(r.user.name, folder)) return -1;
        ez_copy(r.home, SERVICE_HOME, sizeof(r.home));
        ez_copy(r.home + sizeof(SERVICE_HOME) - 1, r.user.name,
                sizeof(r.home) - (sizeof(SERVICE_HOME) - 1));
        /* The kernel validates existing service accounts too: no login/group
           membership and a private home. Never reuse an ordinary account. */
        if (a->user_control(USER_CREATE_SERVICE, &r.user, 0, 0)) return -1;
        ez_copy(run_as, r.user.name, sizeof(run_as));
        if (account(a, run_as, &user) || user.uid < 2 || !user.locked ||
            user.superadmin || *user.groups || !ez_equal(user.home, r.home)) return -1;
    } else if (!*run_as || account(a, run_as, &user)) return -1;

    int pid = ez_launch(a, user.uid, binary, args);
    if (pid <= 0) return -1;
    a->print("Service started: "); a->print(folder);
    a->print(" as "); a->print(run_as);
    a->print(" PID="); number(a, (u32)pid); a->print("\n");
    return 0;
}

static void start_folder(const struct KernelApi* a, const char* root) {
    struct FsDirEntry entry = {0};
    /* This API returns 1 for an entry, 0 for end/failure (not a status code). */
    for (usize i = 0; a->fs_list_dir(root, i, &entry) > 0; i++) {
        if (!entry.is_directory || ez_equal(entry.name, ".") ||
            ez_equal(entry.name, "..")) continue;
        if (start_service(a, root, entry.name)) {
            a->print("Service failed: "); a->print(entry.name);
            a->print(" (check service.json, account and BIN_PATH)\n");
        }
    }
}

static void start_all(const struct KernelApi* a) {
    if (a->fs_is_dir(EZBOOT_SYSTEM_SERVICES)) start_folder(a, EZBOOT_SYSTEM_SERVICES);
    if (!a->fs_is_dir(EZBOOT_SERVICES)) {
        if (!a->fs_mkdir || a->fs_mkdir(EZBOOT_SERVICES))
            a->print("SVCMNGR: service directory unavailable.\n");
        return;
    }
    start_folder(a, EZBOOT_SERVICES);
}

void app_main(const struct KernelApi* a) {
    if (!a || !a->print) return;
    if (!a->user_control || !a->proc_list || !a->proc_getpid) {
        a->print("SVCMNGR: required kernel APIs unavailable.\n");
        return;
    }
    const char* command = a->get_command_line ? a->get_command_line() : "";
    if (!command) command = "";
    int pid = a->proc_getpid();
    /* This only reads the already-public process table and process identity. */
    if (equal_fold(command, "status")) { status(a, pid); return; }
    struct UserInfo self;
    if (a->user_control(USER_CURRENT, 0, &self, sizeof(self)) || self.uid != 0) {
        a->print("SVCMNGR: UID0 (_system) required.\n");
        return;
    }
    if (*command && !ez_equal(command, "--boot")) {
        a->print("SVCMNGR --boot | status\n");
        a->print("start/stop IPC is not implemented; --boot stays resident.\n");
        return;
    }
    if (pid <= 0 || !a->yield || !a->fs_list_dir || !a->fs_is_dir ||
        !a->fs_read_file || !a->fs_is_file) {
        a->print("SVCMNGR: startup APIs unavailable. No services launched.\n");
        return;
    }
    if (existing_manager(a, pid)) {
        a->print("SVCMNGR: already running.\n");
        return;
    }
    start_all(a);
    /* Task teardown cascades to descendants. Remain their parent even after
       failed starts or child exits; no automatic retries or restarts. */
    for (;;) a->yield();
}
