#include "user_api.h"
#include "env_api.h"

#define COMMAND_CAP 1024U
#define PROGRAM_CAP 256U

static int is_space(char c) {
    return c == ' ' || c == '\t';
}

static char to_upper(char c) {
    if (c >= 'a' && c <= 'z') {
        return (char)(c - ('a' - 'A'));
    }
    return c;
}

static int strings_equal_ci(const char* a, const char* b) {
    while (*a && *b) {
        if (to_upper(*a) != to_upper(*b)) {
            return 0;
        }
        a++;
        b++;
    }
    return *a == 0 && *b == 0;
}

static int starts_with_ci(const char* text, const char* prefix) {
    while (*prefix) {
        if (*text == 0 || to_upper(*text) != to_upper(*prefix)) {
            return 0;
        }
        text++;
        prefix++;
    }
    return *text == 0 || is_space(*text);
}

static const char* skip_spaces(const char* text) {
    while (*text && is_space(*text)) {
        text++;
    }
    return text;
}

static void string_copy(char* output, const char* input, usize capacity) {
    usize i = 0;

    if (capacity == 0U) {
        return;
    }
    while (input[i] && i + 1U < capacity) {
        output[i] = input[i];
        i++;
    }
    output[i] = 0;
}

static void read_line(const struct KernelApi* api, char* buffer, usize capacity) {
    usize length = 0;

    buffer[0] = 0;
    while (1) {
        char c = api->read_char();
        if(c==27){string_copy(buffer,"EXIT",capacity);return;}
        if (c == '\n') {
            buffer[length] = 0;
            api->put_char('\n');
            return;
        }
        if (c == '\b') {
            if (length > 0U) {
                length--;
                buffer[length] = 0;
                api->put_char('\b');
            }
            continue;
        }
        if (c < 32 || c > 126 || length + 1U >= capacity) {
            continue;
        }
        buffer[length++] = c;
        buffer[length] = 0;
        api->put_char(c);
    }
}

static int parse_program_and_args(const char* text, char* program,
                                  usize capacity, const char** out_args) {
    usize length = 0;

    text = skip_spaces(text);
    if (*text == 0) {
        return 0;
    }
    char quote=0;
    if(*text=='"'||*text=='\'')quote=*text++;
    while (text[length] && (quote?text[length]!=quote:!is_space(text[length]))) {
        if (length + 1U < capacity) {
            program[length] = text[length];
        }
        length++;
    }
    if (!length || length + 1U > capacity) {
        return 0;
    }
    program[length] = 0;
    text+=length;
    if(quote){
        if(*text!=quote)return 0;
        text++;
        if(*text&&!is_space(*text))return 0;
    }
    *out_args = skip_spaces(text);
    return 1;
}

static int has_extension(const char* path) {
    usize i = 0;
    int dot_after_separator = 0;

    while (path[i]) {
        if (path[i] == '/' || path[i] == '\\') {
            dot_after_separator = 0;
        } else if (path[i] == '.') {
            dot_after_separator = 1;
        }
        i++;
    }
    return dot_after_separator;
}

static void append_bin_if_missing(char* path, usize capacity) {
    usize length = 0;

    if (has_extension(path)) {
        return;
    }
    while (path[length]) {
        length++;
    }
    if (length + 5U > capacity) {
        return;
    }
    path[length++] = '.';
    path[length++] = 'B';
    path[length++] = 'I';
    path[length++] = 'N';
    path[length] = 0;
}

static void join_path(char* output, usize capacity, const char* directory,
                      const char* name) {
    usize length = 0;

    string_copy(output, directory, capacity);
    while (output[length]) {
        length++;
    }
    if (length < capacity) {
        string_copy(output + length, name, capacity - length);
    }
}

static int path_exists(const struct KernelApi* api, const char* path) {
    return !api->fs_is_file || api->fs_is_file(path) != 0;
}

static int current_folder(const struct KernelApi* api, char* out, usize capacity) {
    if (api->cwd_get && api->cwd_get(out, capacity) == 0) return 1;
    string_copy(out, "/", capacity);
    return 1;
}

static void change_folder(const struct KernelApi* api, const char* target) {
    if (!api->cwd_set) { api->print("CD: this kernel has no current folder.\n"); return; }
    if (!*target) target = "~";
    int rc = api->cwd_set(target);
    if (rc == -2) { api->print("CD: not a folder: "); api->print(target); api->print("\n"); }
    else if (rc != 0) { api->print("CD: no such folder: "); api->print(target); api->print("\n"); }
}

static void print_number(const struct KernelApi* api, u32 value, int width) {
    char text[12];
    int n = 0;
    do { text[n++] = (char)('0' + value % 10U); value /= 10U; } while (value && n < 11);
    for (int pad = n; pad < width; pad++) api->put_char(' ');
    while (n) api->put_char(text[--n]);
}

static void list_folder(const struct KernelApi* api, const char* target) {
    char folder[PROGRAM_CAP];
    struct FsDirEntry entry;
    usize index = 0, files = 0, folders = 0;
    if (!*target) { current_folder(api, folder, sizeof(folder)); target = folder; }
    if (!api->fs_list_dir || (api->fs_is_dir && !api->fs_is_dir(target))) {
        api->print("DIR: no such folder: "); api->print(target); api->print("\n");
        return;
    }
    while (api->fs_list_dir(target, index, &entry)) {
        int dots = entry.name[0] == '.' && (!entry.name[1] || (entry.name[1] == '.' && !entry.name[2]));
        if (entry.is_directory) { api->print("  <DIR>    "); if (!dots) folders++; }
        else { print_number(api, entry.size, 9); api->print("  "); files++; }
        api->print(entry.name);
        api->print(entry.is_directory ? "/\n" : "\n");
        index++;
    }
    print_number(api, (u32)files, 0); api->print(" file(s), ");
    print_number(api, (u32)folders, 0); api->print(" folder(s)\n");
}

static const char* binary_alias(const char* program) {
    /* FAT32 lookup is still 8.3-only, so KERNELDBG maps to KERNDBG.BIN. */
    if (strings_equal_ci(program, "KERNELDBG")) {
        return "KERNDBG";
    }
    if (strings_equal_ci(program, "CRASHAPPKERNEL")) {
        return "CRASHKRN";
    }
    if (strings_equal_ci(program, "CRASHBSOD")) {
        return "CRASHBSD";
    }
    return program;
}

static struct EnvRequest g_env;

static int env_ask(const struct KernelApi* api, u32 operation) {
    g_env.size = sizeof(g_env);
    return api->env_control ? api->env_control(operation, &g_env, sizeof(g_env)) : ENV_INVALID;
}

/* The folders of PATH, which the scripts in /SDOS/env make. */
static int find_in_path(const struct KernelApi* api, const char* program,
                        char* output, usize capacity) {
    const char* at = g_env.value;

    string_copy(g_env.name, "PATH", sizeof(g_env.name));
    if (env_ask(api, ENV_GET) != 0) return 0;
    while (*at) {
        usize length = 0;
        while (*at && *at != ':') {
            if (length + 2U < capacity) output[length++] = *at;
            at++;
        }
        if (*at) at++;
        if (!length) continue;
        if (output[length - 1U] != '/') output[length++] = '/';
        output[length] = 0;
        string_copy(output + length, program, capacity - length);
        append_bin_if_missing(output, capacity);
        if (path_exists(api, output)) return 1;
    }
    return 0;
}

/* SET: list; SET NAME: show; SET NAME=VALUE: change, SET NAME=: remove. */
static void set_variable(const struct KernelApi* api, const char* text) {
    usize n = 0;

    if (!api->env_control) { api->print("SET: this kernel has no variables.\n"); return; }
    if (!*text) {
        for (g_env.index = 0; env_ask(api, ENV_LIST) == 0; g_env.index++) {
            api->print(g_env.name); api->print("="); api->print(g_env.value); api->print("\n");
        }
        return;
    }
    while (text[n] && text[n] != '=' && !is_space(text[n]) && n + 1U < sizeof(g_env.name)) { g_env.name[n] = text[n]; n++; }
    g_env.name[n] = 0;
    text = skip_spaces(text + n);
    if (!*text) {
        if (env_ask(api, ENV_GET) == 0) { api->print(g_env.value); api->print("\n"); }
        else api->print("SET: there is no such variable.\n");
        return;
    }
    if (*text != '=') { api->print("Usage: SET [NAME[=VALUE]]\n"); return; }
    text = skip_spaces(text + 1);
    string_copy(g_env.value, text, sizeof(g_env.value));
    if (env_ask(api, *text ? ENV_SET : ENV_UNSET) < 0)
        api->print("SET: a name has letters, digits and _ only, and no digit first.\n");
}

static int resolve_launch_path(const struct KernelApi* api, const char* program,
                               char* output, usize capacity) {
    static const char* search_roots[] = {
        "/SDOS/TERM/TOOLS/",
        "/SDOS/TERM/GAMES/",
        "/SDOS/TERM/CORE/",
        "/SDOS/TERM/",
        "/SDOS/TERM/TEST/",
        "/SDOS/PROGRAMS/SDCUTILS/",
        "/SDOS/GUI/APPS/",
        "/SDOS/GUI/GAMES/",
        "/SDOS/GUI/TEST/",
        "/SDOS/GUI/CORE/",
        "/SDOS/GUI/",
        "/SDOS/"
    };
    const char* resolved_program = binary_alias(program);
    usize i;

    if (strings_equal_ci(program, "SDVM") || strings_equal_ci(program, "SDVM.BIN")) {
        string_copy(output, "/SDOS/PROGRAMS/SDVM/SDVM.BIN", capacity);
        return path_exists(api, output);
    }

    if (strings_equal_ci(program, "PYTHON") || strings_equal_ci(program, "PYTHON.BIN") || strings_equal_ci(program, "SDPYTHON")) {
        string_copy(output, "/SDOS/PROGRAMS/SDPYTHON/BIN/PYTHON.BIN", capacity);
        return path_exists(api, output);
    }

    if (program[0] == '/' || program[0] == '~') {
        string_copy(output, program, capacity);
        append_bin_if_missing(output, capacity);
        return path_exists(api, output);
    }
    /* A path ("./X", "SUB/X.BIN", "../X") is relative to the current folder. */
    int explicit_path = program[0] == '.';
    for (i = 0; program[i]; i++) if (program[i] == '/') explicit_path = 1;
    if (!explicit_path) {
        if (find_in_path(api, resolved_program, output, capacity)) return 1;
        /* Without the scripts, and for what they leave out. */
        for (i = 0; i < sizeof(search_roots) / sizeof(search_roots[0]); i++) {
            join_path(output, capacity, search_roots[i], resolved_program);
            append_bin_if_missing(output, capacity);
            if (path_exists(api, output)) {
                return 1;
            }
        }
    }
    /* Then the current folder: the kernel resolves relative paths. */
    if (!current_folder(api, output, capacity)) return 0;
    usize length = 0;
    while (output[length]) length++;
    if (length > 1 && length + 1U < capacity) output[length++] = '/';
    output[length] = 0;
    string_copy(output + length, program, capacity - length);
    append_bin_if_missing(output, capacity);
    return path_exists(api, output) && api->fs_is_dir && !api->fs_is_dir(output);
}

static int run_program_line(const struct KernelApi* api, const char* line) {
    char program[PROGRAM_CAP];
    char path[PROGRAM_CAP];
    const char* args;

    if (!parse_program_and_args(line, program, sizeof(program), &args) ||
        !resolve_launch_path(api, program, path, sizeof(path))) {
        return -1;
    }
    if (api->run_bin_with_args) {
        return api->run_bin_with_args(path, args);
    }
    if (api->run_bin) {
        return api->run_bin(path);
    }
    return -1;
}

static void show_help(const struct KernelApi* api) {
    api->print("Terminal built-ins:\n");
    api->print("  HELP              show this message\n");
    api->print("  ABOUT             show terminal information\n");
    api->print("  RUN app [args]    start an application process\n");
    api->print("  CD [folder]       change the current folder (no folder: home)\n");
    api->print("  PWD               print the current folder\n");
    api->print("  DIR / LS [folder] list a folder (default: the current one)\n");
    api->print("  SET [name[=value]] show or change variables for this terminal\n\n");
    api->print("All other commands are loaded as real .BIN files.\n");
    api->print("They are looked for in the folders of PATH (scripts in /SDOS/env), then in the current one.\n");
    api->print("Relative file names (X.TXT, ../A, SUB/B) start from the current folder.\n");
    api->print("Examples:\n");
    api->print("  DD if=/dev/zero of=/TEST.BIN bs=512 count=4\n");
    api->print("  KERNELDBG\n");
    api->print("  KERNELDBG -o /KDBG.TXT\n");
    api->print("  NET PING 10.0.2.2\n");
    api->print("  CURL -L http://google.com\n");
}

static void show_about(const struct KernelApi* api) {
    api->print("SDOS terminal\n");
    api->print("Only HELP, ABOUT, RUN, SET, CD, PWD and DIR/LS are built into the terminal.\n");
    api->print("Every other command is resolved and executed from FAT32.\n");
}

static void handle_run(const struct KernelApi* api, const char* command) {
    char program[PROGRAM_CAP];
    char path[PROGRAM_CAP];
    const char* args;
    int pid;

    if (!api->proc_spawn) {
        /* Ports without a scheduler can still use the normal app loader. */
        if (run_program_line(api, skip_spaces(command + 3)) != 0)
            api->print("RUN failed.\n");
        return;
    }
    if (!parse_program_and_args(skip_spaces(command + 3), program,
                                sizeof(program), &args)) {
        api->print("Usage: RUN app [args]\n");
        return;
    }
    if (!resolve_launch_path(api, program, path, sizeof(path))) {
        api->print("RUN failed: file not found.\n");
        return;
    }
    pid = api->proc_spawn(path, args, 1);
    if (pid < 0) {
        api->print("RUN failed.\n");
        return;
    }
    api->print("Application process started.\n");
}

static void execute_command(const struct KernelApi* api, const char* command) {
    if (strings_equal_ci(command, "HELP")) {
        show_help(api);
        return;
    }
    if (strings_equal_ci(command, "ABOUT")) {
        show_about(api);
        return;
    }
    if (starts_with_ci(command, "RUN")) {
        handle_run(api, command);
        return;
    }
    if (starts_with_ci(command, "SET")) {
        set_variable(api, skip_spaces(command + 3));
        return;
    }
    if (starts_with_ci(command, "CD")) {
        change_folder(api, skip_spaces(command + 2));
        return;
    }
    if (strings_equal_ci(command, "CD..")) {
        change_folder(api, "..");
        return;
    }
    if (strings_equal_ci(command, "PWD")) {
        char folder[PROGRAM_CAP];
        current_folder(api, folder, sizeof(folder));
        api->print(folder);
        api->print("\n");
        return;
    }
    if (starts_with_ci(command, "DIR") || starts_with_ci(command, "LS")) {
        list_folder(api, skip_spaces(command + (to_upper(command[0]) == 'D' ? 3 : 2)));
        return;
    }
    if (run_program_line(api, command) != 0) {
        api->print("Unknown command or application failed. Type HELP.\n");
    }
}

void app_main(const struct KernelApi* api) {
    char line[COMMAND_CAP];
    const char* startup = api->get_command_line ? api->get_command_line() : "";

    if (starts_with_ci(startup, "-c")) {
        const char* command = skip_spaces(startup + 2);
        if (*command == 0) {
            api->print("Usage: TERMINAL.BIN -c command\n");
            return;
        }
        execute_command(api, command);
        return;
    }

    int recovery=strings_equal_ci(startup,"--recovery");
    if(recovery){
        api->print("\nSDOS RECOVERY TERMINAL (SDOS_SYS only)\n");
        api->print("No account database, OOBE or services. /data, /home and /programs are unavailable.\n");
        api->print("Read-only media stays read-only. EXIT stops recovery; POWER REBOOT retries boot.\n");
    }else{
        api->clear();
        api->print("Hello World!\n");
    }
    api->print("SDOS terminal loaded from /SDOS/TERM/CORE/TERMINAL.BIN\n");
    api->print("Type HELP for commands.\n\n");
    while (1) {
        const char* command;
        if (recovery) api->print("RECOVERY> ");
        else if (api->cwd_get) {
            char folder[PROGRAM_CAP];
            current_folder(api, folder, sizeof(folder));
            api->print(folder);
            api->print("> ");
        } else api->print("> ");
        read_line(api, line, sizeof(line));
        command = skip_spaces(line);
        if(strings_equal_ci(command,"EXIT"))return;
        if (*command != 0) {
            execute_command(api, command);
        }
    }
}
