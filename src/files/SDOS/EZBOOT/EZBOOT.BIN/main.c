#include "ezboot.h"
#include "gui_common.h"

#define TERMINAL "/SDOS/TERM/CORE/TERMINAL.BIN"
#define DESKTOP "/SDOS/GUI/CORE/DESKTOP.BIN"
#define WM "/SDOS/GUI/CORE/WM.BIN"
#define GUI_TIMEOUT_MS 8000U
#define GUI_POLL_LIMIT 100000U
#define GUI_START_MS 90000U     /* the window manager and its files from a slow USB stick */
#define FORM_WIDTH 640
#define FORM_HEIGHT 480

struct Form {
    char value[5][128];
    usize overflow[5];
    int focus, setup, after_cr;
    const char* message;
};

static const char* labels[] = {
    "Username", "Password", "Confirm password", "Root password", "Confirm root password"
};

static int member(const char* groups, const char* wanted) {
    while (*groups) {
        while (*groups == ' ') groups++;
        const char* begin = groups;
        while (*groups && *groups != ' ') groups++;
        const char* key = wanted;
        while (begin < groups && *key && *begin == *key) { begin++; key++; }
        if (begin == groups && !*key) return 1;
    }
    return 0;
}

static int read_text(const struct KernelApi* a, const char* path, char* out, usize cap) {
    usize n = 0;
    if (cap < 2 || a->fs_read_file(path, out, cap - 1, &n) || n >= cap - 1) return -1;
    for (usize i = 0; i < n; i++) if (!out[i]) return -1;
    out[n] = 0;
    return 0;
}

static int whitespace(char c) {
    return c == ' ' || c == '\n' || c == '\r' || c == '\t';
}

static int complete(const struct KernelApi* a) {
    char text[32];
    if (read_text(a, EZBOOT_FLAG, text, sizeof(text))) return 0;
    char* p = text;
    while (whitespace(*p)) p++;
    usize n = 0;
    while (p[n]) n++;
    while (n && whitespace(p[n - 1])) p[--n] = 0;
    return ez_equal(p, "true");
}

static int mark_complete(const struct KernelApi* a) {
    const char* dirs[] = {"/home/_system/AppData", EZBOOT_DIRECTORY};
    const char* temporary = EZBOOT_DIRECTORY "/oobe_completed.tmp";
    for (unsigned i = 0; i < 2; i++)
        if (!a->fs_is_dir(dirs[i]) && a->fs_mkdir(dirs[i])) return -1;
    /* Commit the database first; a flag failure must not reopen password setup. */
    if (a->fs_write_file(temporary, "true\n", 5)) return -1;
    int rc = 0;
    if (a->fs_is_file(EZBOOT_FLAG)) rc = a->fs_delete_file(EZBOOT_FLAG);
    if (!rc) rc = a->fs_rename(temporary, EZBOOT_FLAG);
    if (rc) (void)a->fs_delete_file(temporary);
    return rc;
}

static int configured(const struct KernelApi* a) {
    struct UserRequest request = {0};
    struct UserInfo user;
    while (!a->user_control(USER_LIST, &request, &user, sizeof(user))) {
        if (ez_equal(user.name, "root")) return !user.locked;
        request.index++;
    }
    /* Missing root or enumeration failure is not permission to reset passwords. */
    return 1;
}

static int display_gui(const struct KernelApi* a, int setup) {
    char json[1024], value[16];
    if (!a->fs_is_file(EZBOOT_CONFIG)) return 1;
    if (read_text(a, EZBOOT_CONFIG, json, sizeof(json))) return 0;
    int rc = ez_json_string(json, setup ? "oobe_display" : "login_screen_display",
                            value, sizeof(value));
    return rc == 0 || (rc == 1 && ez_equal(value, "gui"));
}

static int alive(const struct KernelApi* a, int pid) {
    struct ProcessInfo process;
    for (usize i = 0; a->proc_list(i, &process); i++)
        if (process.pid == pid) return 1;
    return 0;
}

static int timed_out(const struct KernelApi* a, u32 start, unsigned polls) {
    return polls >= GUI_POLL_LIMIT || (u32)(a->uptime_ms() - start) >= GUI_TIMEOUT_MS;
}

static int session_wm(const struct KernelApi* a, u32 uid);

static int connect_gui(const struct KernelApi* a) {
    if (!a->desktop_start || !a->uptime_ms) return -1;
    u32 start = a->uptime_ms();
    for (;;) {
        int rc = a->desktop_start(DESKTOP_CONNECT);
        if (!rc) return 0;
        /* A window manager that ended gives an error at once: only a slow one is waited for. */
        if (rc < 0 || (u32)(a->uptime_ms() - start) >= GUI_START_MS) {
            a->desktop_start(DESKTOP_DISCONNECT);
            return -1;
        }
        a->yield();
    }
}

static int close_gui(const struct KernelApi* a) {
    if (!a->desktop_start) return 0;
    if (!a->uptime_ms) return -1;
    struct UserInfo self;
    if (a->user_control(USER_CURRENT, 0, &self, sizeof(self))) return -1;
    int wm = session_wm(a, self.uid);
    if (a->desktop_start(DESKTOP_STATUS) > 0 &&
        a->desktop_start(DESKTOP_EXIT_PENDING) <= 0) {
        if (a->desktop_start(DESKTOP_CONNECT)) return -1;
        if (a->desktop_start(DESKTOP_REQUEST_TEXT)) {
            a->desktop_start(DESKTOP_DISCONNECT);
            return -1;
        }
    }
    a->desktop_start(DESKTOP_DISCONNECT);
    u32 start = a->uptime_ms();
    for (unsigned polls = 0; a->desktop_start(DESKTOP_STATUS) > 0 || (wm && alive(a, wm)); polls++) {
        if (timed_out(a, start, polls)) return -1;
        /* A timed-out CONNECT may leave WM queued but not yet active. Do not
           let it start an unauthenticated desktop after falling back to CLI. */
        if (wm && a->desktop_start(DESKTOP_STATUS) <= 0) (void)a->proc_kill(wm);
        a->yield();
    }
    /* A window manager that was stopped while it started leaves the screen in graphics mode,
       where the text sign-in cannot be seen. */
    struct VideoInfo video;
    if (a->video_get_info && a->video_set_mode && a->desktop_start(DESKTOP_STATUS) <= 0 &&
        !a->video_get_info(&video) && video.mode != VIDEO_MODE_TEXT)
        a->video_set_mode(VIDEO_MODE_TEXT);
    return 0;
}

/* The kernel adopts a normally exiting process's children into its living
   parent. Re-scan after every yield: no UID-wide sweep can safely spare services. */
static int stop_children(const struct KernelApi* a, int parent, int preserve_pid) {
    u32 start = a->uptime_ms();
    for (unsigned polls = 0;; polls++) {
        if (preserve_pid && !alive(a, preserve_pid)) return -1;
        struct ProcessInfo process;
        int found = 0;
        for (usize i = 0; a->proc_list(i, &process); i++) {
            if (process.ppid != parent || process.pid == parent || process.pid == preserve_pid) continue;
            found = 1;
            (void)a->proc_kill(process.pid);
        }
        if (!found) return 0;
        if (timed_out(a, start, polls)) return -1;
        a->yield();
    }
}

static int session_wm(const struct KernelApi* a, u32 uid) {
    struct ProcessInfo process;
    for (usize i = 0; a->proc_list(i, &process); i++) {
        if (!ez_equal(process.path, WM)) continue;
        struct UserRequest request = {.pid = process.pid};
        struct UserInfo owner;
        if (!a->user_control(USER_PROCESS, &request, &owner, sizeof(owner)) &&
            owner.uid == uid) return process.pid;
    }
    return 0;
}

static int service_manager(const struct KernelApi* a, int parent) {
    struct ProcessInfo process;
    for (usize i = 0; a->proc_list(i, &process); i++) {
        if (process.ppid != parent ||
            !ez_equal(process.path, "/SDOS/EZBOOT/SVCMNGR.BIN")) continue;
        struct UserRequest request = {.pid = process.pid};
        struct UserInfo owner;
        if (!a->user_control(USER_PROCESS, &request, &owner, sizeof(owner)) && !owner.uid)
            return process.pid;
    }
    return 0;
}

static int end_session(const struct KernelApi* a, int parent, u32 uid, int preserve_pid) {
    /* If the manager died, its adopted children are ambiguous. Fail closed,
       rather than accidentally kill services sharing the interactive UID. */
    if (preserve_pid && !alive(a, preserve_pid)) return -1;
    int wm = session_wm(a, uid);
    if (a->desktop_start && a->desktop_start(DESKTOP_STATUS) > 0 &&
        a->desktop_start(DESKTOP_EXIT_PENDING) <= 0) {
        /* CONNECT an existing desktop only: never create one during logout. */
        if (a->desktop_start(DESKTOP_CONNECT)) return -1;
        a->desktop_start(DESKTOP_REQUEST_TEXT);
    }
    int rc = stop_children(a, parent, preserve_pid);
    if (wm && stop_children(a, wm, 0)) rc = -1;
    if (close_gui(a)) rc = -1;
    if (wm && a->desktop_start && a->desktop_start(DESKTOP_STATUS) <= 0) {
        if (alive(a, wm)) (void)a->proc_kill(wm);
        u32 start = a->uptime_ms();
        for (unsigned polls = 0; alive(a, wm); polls++) {
            if (timed_out(a, start, polls)) { rc = -1; break; }
            a->yield();
        }
    }
    return rc;
}

static void session(const struct KernelApi* a, int gui, u32 uid) {
    int own_pid = a->proc_getpid();
    int text = !gui;
    if (gui) {
        if (!connect_gui(a)) {
            /* Inherit the authenticated UID, never call privileged USER_RUN_AS. */
            int pid = a->proc_spawn(DESKTOP, "", 1);
            if (pid > 0) {
                while (a->desktop_start(DESKTOP_STATUS) > 0 &&
                       a->desktop_start(DESKTOP_EXIT_PENDING) == 0 && alive(a, pid))
                    a->yield();
                /* "Exit" in the start menu goes back to the login, "Text mode" to a terminal. */
                int pending = a->desktop_start(DESKTOP_EXIT_PENDING);
                text = pending != DESKTOP_EXIT_LOGIN &&
                       (pending > 0 || a->desktop_start(DESKTOP_STATUS) <= 0);
            } else {
                text = 1;
            }
            if (end_session(a, own_pid, uid, 0)) return;
        } else {
            if (close_gui(a)) return;
            text = 1;
        }
    }
    if (text) {
        int pid = a->proc_spawn(TERMINAL, "", 1);
        if (pid > 0) while (alive(a, pid)) a->yield();
        else a->print("EZBOOT: terminal could not start.\n");
    }
    (void)end_session(a, own_pid, uid, 0);
}

static void clear_passwords(struct Form* f) {
    for (int i = 1; i < 5; i++) {
        ez_wipe(f->value[i], sizeof(f->value[i]));
        f->overflow[i] = 0;
    }
    f->focus = *f->value[0] ? 1 : 0;
}

/* Track excess input instead of silently authenticating a truncated password.
   Backspace first removes excess characters, then the stored characters. */
static int edit_field(char* text, usize cap, usize* overflow, u8 ch) {
    usize n = 0;
    while (text[n]) n++;
    if (ch == 8 || ch == 127) {
        if (*overflow) { --*overflow; return 0; }
        if (n) { text[n - 1] = 0; return -1; }
    } else if (ch >= 32 && ch < 127) {
        if (n + 1 < cap) { text[n] = (char)ch; text[n + 1] = 0; return 1; }
        if (*overflow != (usize)-1) ++*overflow;
    }
    return 0;
}

static u8 form_key(struct Form* f, u8 ch) {
    if (!ch) return 0;
    if (f->after_cr && ch == '\n') { f->after_cr = 0; return 0; }
    f->after_cr = ch == '\r';
    return ch;
}

static void cli_line(const struct KernelApi* a, struct Form* f, int field) {
    char* text = f->value[field];
    ez_wipe(text, sizeof(f->value[field]));
    f->overflow[field] = 0;
    for (;;) {
        u8 ch = form_key(f, (u8)a->read_char());
        if (ch == '\r' || ch == '\n') { a->print("\n"); return; }
        int changed = edit_field(text, field ? 128 : 32, &f->overflow[field], ch);
        if (changed < 0) a->print("\b \b");
        if (changed > 0) a->put_char(field ? '*' : (char)ch);
        if (!ch) a->yield();
    }
}

static void cli_form(const struct KernelApi* a, struct Form* f) {
    a->clear();
    a->print(f->setup ? "SDOS EZBOOT - First-time setup\n" : "SDOS EZBOOT - Sign in\n");
    if (f->message) { a->print(f->message); a->print("\n"); }
    if (f->setup) a->print("Create a normal account and a separate root password.\n");
    for (int i = 0; i < (f->setup ? 5 : 2); i++) {
        a->print(labels[i]);
        a->print(": ");
        cli_line(a, f, i);
    }
}

#include "screens.h"

static const char* validate_form(const struct Form* f) {
    for (int i = 0; i < (f->setup ? 5 : 2); i++)
        if (f->overflow[i]) return "Input too long. Re-enter the affected field.";
    if (!*f->value[0] || !*f->value[1]) return "Enter a username and password.";
    if (!f->setup) return 0;
    const char* name = f->value[0];
    if (*name == '_' || ez_equal(name, "root")) return "Choose a normal account name, not root or _system.";
    for (; *name; name++)
        if (!((*name >= 'a' && *name <= 'z') || (*name >= '0' && *name <= '9') ||
              *name == '_' || *name == '-'))
            return "Use lowercase letters, digits, - or _ for the username.";
    if (!*f->value[3]) return "A separate root password is required.";
    if (!ez_equal(f->value[1], f->value[2]) || !ez_equal(f->value[3], f->value[4]))
        return "Passwords do not match. Please re-enter them.";
    return 0;
}

/* USER_AUTHENTICATE always verifies passwords, even for this privileged caller.
   USER_LOGIN is deliberately not used: its administrative bypass is not login. */
static int submit_form(const struct KernelApi* a, struct Form* f, struct UserInfo* user) {
    f->message = validate_form(f);
    if (f->message) { clear_passwords(f); return -1; }
    if (f->setup) {
        struct UserSetupRequest request = {.size = sizeof(request)};
        ez_copy(request.name, f->value[0], sizeof(request.name));
        ez_copy(request.password, f->value[1], sizeof(request.password));
        ez_copy(request.root_password, f->value[3], sizeof(request.root_password));
        a->print("Creating account and password hashes...\n");
        int rc = a->user_control(USER_SETUP, (const struct UserRequest*)&request, 0, 0);
        ez_wipe(&request, sizeof(request));
        for (int i = 2; i < 5; i++) ez_wipe(f->value[i], sizeof(f->value[i]));
        if (rc) {
            if (rc == USER_DENIED && configured(a)) f->setup = 0;
            f->message = rc == USER_EXISTS ? "Account/home already exists. Choose another name." :
                         rc == USER_DENIED ? "Setup unavailable. Sign in to an existing account." :
                         "Setup failed. Check account name and disk space.";
            clear_passwords(f);
            return -1;
        }
        f->setup = 0;
    }
    struct UserRequest request = {0};
    ez_copy(request.name, f->value[0], sizeof(request.name));
    ez_copy(request.password, f->value[1], sizeof(request.password));
    int rc = a->user_control(USER_AUTHENTICATE, &request, user, sizeof(*user));
    ez_wipe(&request, sizeof(request));
    clear_passwords(f);
    if (rc || user->locked || !member(user->groups, "canlogin") || !user->uid) {
        f->message = "Sign-in failed. Check credentials and canlogin access.";
        return -1;
    }
    if (!complete(a) && mark_complete(a)) {
        f->message = "Could not save setup flag. Check disk space and retry.";
        return -1;
    }
    return 0;
}

static void hold_supervisor(const struct KernelApi* a, const char* message) {
    a->print(message);
    /* Never return into a privileged boot shell on an unrecoverable failure. */
    for (;;) a->yield();
}

#include "data_security.h"

/* "mode": "appos" in the configuration: until the next start of SDOS only the programs of SDOS, those that
   an administrator put into the system folders and the apps of SDOSAppBox run (USER_APP_MODE). */
static void app_mode(const struct KernelApi* a) {
    char json[1024], value[16];
    if (!a->fs_is_file(EZBOOT_CONFIG)) return;
    int rc = read_text(a, EZBOOT_CONFIG, json, sizeof(json)) ? -1 : ez_json_string(json, "mode", value, sizeof(value));
    if (!rc || (rc == 1 && ez_equal(value, "normal"))) return;
    struct UserAppModeRequest request = {.size = sizeof(request), .on = 1};
    /* A mistake in the file must not quietly turn the protection off. */
    if (rc < 0 || !ez_equal(value, "appos")) a->print("EZBOOT: " EZBOOT_CONFIG " is damaged or has an unknown mode: using AppOS.\n");
    if (a->user_control(USER_APP_MODE, (const struct UserRequest*)&request, (struct UserInfo*)&request, sizeof(request)) || request.on != 1)
        hold_supervisor(a, "EZBOOT: the AppOS mode could not be turned on.\n");
}

void app_main(const struct KernelApi* a) {
    if (!a || !a->print || !a->yield) return;
    if (!a->user_control || !a->proc_list || !a->proc_spawn || !a->proc_kill ||
        !a->proc_getpid || !a->uptime_ms)
        hold_supervisor(a, "EZBOOT: required session APIs unavailable.\n");
    const char* args = a->get_command_line ? a->get_command_line() : "";
    struct UserInfo self;
    if (a->user_control(USER_CURRENT, 0, &self, sizeof(self)))
        hold_supervisor(a, "EZBOOT: cannot determine current identity.\n");
    if (ez_equal(args, "--session-gui") || ez_equal(args, "--session-cli")) {
        if (!self.uid || self.locked || !member(self.groups, "canlogin")) return;
        session(a, ez_equal(args, "--session-gui"), self.uid);
        return;
    }
    if (self.uid != 0 || !self.superadmin)
        hold_supervisor(a, "EZBOOT supervisor requires the _system boot identity.\n");
    if (!a->read_char || !a->read_char_nonblock || !a->put_char || !a->clear ||
        !a->fs_is_file || !a->fs_is_dir || !a->fs_read_file || !a->fs_write_file ||
        !a->fs_delete_file || !a->fs_rename || !a->fs_mkdir)
        hold_supervisor(a, "EZBOOT: required login APIs unavailable.\n");
    /* Full data-key conversion is a boot barrier: no services/account writes
       or login until the engine confirms a writable, completed reset. */
    data_security(a);
    app_mode(a);
    ez_services(a);
    int manager_pid = service_manager(a, a->proc_getpid());
    for (;;) {
        struct Form form = {0};
        form.setup = !complete(a) && !configured(a);
        int gui = display_gui(a, form.setup);
        if (!complete(a) && !form.setup)
            form.message = "Existing accounts found. Sign in to complete setup.";
        for (;;) {
            int result = gui ? gui_form(a, &form) : 0;
            if (result < 0) {
                ez_wipe(&form, sizeof(form));
                hold_supervisor(a, "EZBOOT: desktop did not stop; login remains locked.\n");
            }
            if (result == 2) { gui = display_gui(a, 0); continue; }
            if (!result) { gui = 0; cli_form(a, &form); }
            struct UserInfo user = {0};
            if (submit_form(a, &form, &user)) continue;
            int pid = ez_launch(a, user.uid, EZBOOT_PATH, gui ? "--session-gui" : "--session-cli");
            ez_wipe(&form, sizeof(form));
            if (pid <= 0) {
                a->print("EZBOOT: session could not start. Please sign in again.\n");
                break;
            }
            while (alive(a, pid)) a->yield();
            /* Kernel adoption moves surviving children of the session here. */
            if (end_session(a, a->proc_getpid(), user.uid, manager_pid))
                hold_supervisor(a, "EZBOOT: session cleanup failed; login remains locked.\n");
            break;
        }
    }
}
