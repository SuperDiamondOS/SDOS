#include "user_api.h"

#define COMMAND_CAP 1024U
#define PROGRAM_CAP 128U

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

static const char* binary_alias(const char* program) {
    /* FAT32 lookup is still 8.3-only, so KERNELDBG maps to KERNDBG.BIN. */
    if (strings_equal_ci(program, "KERNELDBG")) {
        return "KERNDBG";
    }
    return program;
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
    for (i = 0; i < sizeof(search_roots) / sizeof(search_roots[0]); i++) {
        join_path(output, capacity, search_roots[i], resolved_program);
        append_bin_if_missing(output, capacity);
        if (path_exists(api, output)) {
            return 1;
        }
    }
    return 0;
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
    api->print("  RUN app [args]    start an application process\n\n");
    api->print("All other commands are loaded as real .BIN files.\n");
    api->print("Search path starts at /SDOS/TERM/TOOLS/.\n");
    api->print("Examples:\n");
    api->print("  DD if=/dev/zero of=/TEST.BIN bs=512 count=4\n");
    api->print("  KERNELDBG\n");
    api->print("  KERNELDBG -o /KDBG.TXT\n");
    api->print("  NET PING 10.0.2.2\n");
    api->print("  CURL -L http://google.com\n");
}

static void show_about(const struct KernelApi* api) {
    api->print("SDOS terminal\n");
    api->print("Only HELP, ABOUT, and RUN are built into the terminal.\n");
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
        api->print(recovery?"RECOVERY> ":"> ");
        read_line(api, line, sizeof(line));
        command = skip_spaces(line);
        if(strings_equal_ci(command,"EXIT"))return;
        if (*command != 0) {
            execute_command(api, command);
        }
    }
}
