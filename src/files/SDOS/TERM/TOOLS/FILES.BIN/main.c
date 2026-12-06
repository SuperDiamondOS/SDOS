#include "user_api.h"

#define MAX_ENTRIES 64
#define PATH_BUFFER_SIZE 128
#define EDITOR_BUFFER_SIZE 8192

static char to_upper(char c) {
    if (c >= 'a' && c <= 'z') {
        return (char)(c - ('a' - 'A'));
    }
    return c;
}

static void string_copy(char* dst, const char* src, usize max_len) {
    usize i = 0;

    if (max_len == 0) {
        return;
    }

    while (src[i] && i + 1 < max_len) {
        dst[i] = src[i];
        i++;
    }

    dst[i] = 0;
}

static usize string_length(const char* s) {
    usize len = 0;
    while (s[len]) {
        len++;
    }
    return len;
}

static int is_printable_ascii(char c) {
    return c >= 32 && c <= 126;
}

static void print_safe_name(const struct KernelApi* api, const char* name) {
    usize i = 0;
    while (name[i] && i < FS_NAME_MAX - 1) {
        char c = name[i];
        api->put_char(is_printable_ascii(c) ? c : '?');
        i++;
    }
}

static void print_uint(const struct KernelApi* api, u32 value) {
    char buffer[11];
    usize pos = 0;

    if (value == 0) {
        api->print("0");
        return;
    }

    while (value > 0 && pos < sizeof(buffer)) {
        buffer[pos++] = (char)('0' + (value % 10U));
        value /= 10U;
    }

    while (pos > 0) {
        api->put_char(buffer[--pos]);
    }
}

static void build_child_path(char* out_path, usize out_size, const char* base, const char* name) {
    usize len = 0;
    out_path[0] = 0;

    if (base[0] == 0) {
        string_copy(out_path, "/", out_size);
        len = 1;
    } else {
        string_copy(out_path, base, out_size);
        len = string_length(out_path);
    }

    if (len == 0) {
        string_copy(out_path, "/", out_size);
        len = 1;
    }

    if (len > 1 && out_path[len - 1] == '/') {
        out_path[len - 1] = 0;
        len--;
    }

    if (len + 1 < out_size) {
        out_path[len++] = '/';
        out_path[len] = 0;
    }

    string_copy(out_path + len, name, out_size - len);
}

static void parent_path(char* path) {
    usize len = string_length(path);

    if (len <= 1) {
        string_copy(path, "/", PATH_BUFFER_SIZE);
        return;
    }

    while (len > 1 && path[len - 1] == '/') {
        path[--len] = 0;
    }

    while (len > 1 && path[len - 1] != '/') {
        path[--len] = 0;
    }

    if (len > 1) {
        path[len - 1] = 0;
    } else {
        string_copy(path, "/", PATH_BUFFER_SIZE);
    }
}

static int has_bin_extension(const char* name) {
    usize len = string_length(name);
    return len >= 4 &&
           to_upper(name[len - 4]) == '.' &&
           to_upper(name[len - 3]) == 'B' &&
           to_upper(name[len - 2]) == 'I' &&
           to_upper(name[len - 1]) == 'N';
}

static int is_dot_name(const char* name) {
    return name[0] == '.' && name[1] == 0;
}

static int is_dotdot_name(const char* name) {
    return name[0] == '.' && name[1] == '.' && name[2] == 0;
}

static usize load_entries(const struct KernelApi* api, const char* path, struct FsDirEntry* entries) {
    usize count = 0;
    while (count < MAX_ENTRIES && api->fs_list_dir(path, count, &entries[count])) {
        count++;
    }
    return count;
}

static void draw_browser(const struct KernelApi* api, const char* path, struct FsDirEntry* entries, usize count, usize selected) {
    usize i;

    api->clear();
    api->print("FILES.BIN\n");
    api->print("Path: ");
    api->print(path);
    api->print("\n");
    api->print("W/S move  ENTER open/run/edit  B back  R refresh  Q quit\n");
    api->print("C create file  N mkdir  X delete  M rename\n\n");

    if (count == 0) {
        api->print("(empty directory)\n");
        return;
    }

    for (i = 0; i < count; i++) {
        api->print((i == selected) ? "> " : "  ");

        if (entries[i].is_directory) {
            api->print("[DIR] ");
            print_safe_name(api, entries[i].name);
        } else {
            api->print("      ");
            print_safe_name(api, entries[i].name);
            api->print(" (");
            print_uint(api, entries[i].size);
            api->print(" bytes)");
        }
        api->print("\n");
    }
}

static void read_line(const struct KernelApi* api, char* out, usize out_size) {
    usize len = 0;
    for (;;) {
        char c = api->read_char();
        if (c == '\n') {
            out[len] = 0;
            api->put_char('\n');
            return;
        }
        if (c == '\b') {
            if (len > 0) {
                len--;
                api->put_char('\b');
            }
            continue;
        }
        if (c < 32 || c > 126 || len + 1 >= out_size) {
            continue;
        }
        out[len++] = c;
        out[len] = 0;
        api->put_char(c);
    }
}

static int prompt_text(const struct KernelApi* api, const char* title, char* out, usize out_size) {
    api->clear();
    api->print(title);
    api->print(": ");
    read_line(api, out, out_size);
    return out[0] != 0;
}

static usize line_start(const char* text, usize cursor) {
    while (cursor > 0 && text[cursor - 1] != '\n') {
        cursor--;
    }
    return cursor;
}

static usize line_end(const char* text, usize len, usize start) {
    while (start < len && text[start] != '\n') {
        start++;
    }
    return start;
}

static usize min_usize(usize a, usize b) {
    return (a < b) ? a : b;
}

static void draw_editor(const struct KernelApi* api, const char* path, const char* text, usize len, usize cursor, int topbar_focus, int topbar_choice) {
    usize i;

    api->clear();
    api->print(topbar_focus ? "Topbar: LEFT/RIGHT select  ENTER confirm  DOWN edit\n" : "Topbar: UP focus actions\n");
    if (topbar_choice == 0) {
        api->print(topbar_focus ? ">> SAVE <<   [QUIT]\n" : "[SAVE]   [QUIT]\n");
    } else {
        api->print(topbar_focus ? "[SAVE]   >> QUIT <<\n" : "[SAVE]   [QUIT]\n");
    }
    api->print("File: ");
    api->print(path);
    api->print("\n\n");

    for (i = 0; i < len; i++) {
        if (i == cursor) {
            api->put_char('|');
        }

        if (text[i] == '\r') {
            continue;
        }

        if (text[i] == '\n') {
            api->put_char('\n');
            continue;
        }

        if (text[i] == '\t') {
            api->print("    ");
            continue;
        }

        api->put_char(is_printable_ascii(text[i]) ? text[i] : '?');
    }

    if (cursor == len) {
        api->put_char('|');
    }
}

static int editor_insert(char* text, usize* len, usize* cursor, char c) {
    usize i;

    if (*len + 1 >= EDITOR_BUFFER_SIZE) {
        return 0;
    }

    for (i = *len; i > *cursor; i--) {
        text[i] = text[i - 1];
    }

    text[*cursor] = c;
    (*cursor)++;
    (*len)++;
    text[*len] = 0;
    return 1;
}

static void editor_backspace(char* text, usize* len, usize* cursor) {
    usize i;

    if (*cursor == 0 || *len == 0) {
        return;
    }

    for (i = *cursor - 1; i + 1 < *len; i++) {
        text[i] = text[i + 1];
    }

    (*cursor)--;
    (*len)--;
    text[*len] = 0;
}

static void editor_move_left(usize* cursor) {
    if (*cursor > 0) {
        (*cursor)--;
    }
}

static void editor_move_right(usize* cursor, usize len) {
    if (*cursor < len) {
        (*cursor)++;
    }
}

static void editor_move_up(const char* text, usize len, usize* cursor) {
    usize cur_start;
    usize prev_end;
    usize prev_start;
    usize col;

    (void)len;
    cur_start = line_start(text, *cursor);
    if (cur_start == 0) {
        return;
    }

    prev_end = cur_start - 1;
    prev_start = line_start(text, prev_end);
    col = *cursor - cur_start;
    *cursor = prev_start + min_usize(col, prev_end - prev_start);
}

static void editor_move_down(const char* text, usize len, usize* cursor) {
    usize cur_start = line_start(text, *cursor);
    usize cur_end = line_end(text, len, cur_start);
    usize next_start;
    usize next_end;
    usize col = *cursor - cur_start;

    if (cur_end >= len) {
        return;
    }

    next_start = cur_end + 1;
    if (next_start > len) {
        return;
    }

    next_end = line_end(text, len, next_start);
    *cursor = next_start + min_usize(col, next_end - next_start);
}

static void edit_text_file(const struct KernelApi* api, const char* path) {
    static char buffer[EDITOR_BUFFER_SIZE];
    usize size = 0;
    usize cursor = 0;
    int topbar_focus = 0;
    int topbar_choice = 0;

    if (api->fs_read_file(path, buffer, EDITOR_BUFFER_SIZE - 1, &size) != 0) {
        api->clear();
        api->print("Could not open file for editing.\n");
        api->print("Press any key to continue...");
        (void)api->read_char();
        return;
    }

    buffer[size] = 0;

    for (;;) {
        char key;

        draw_editor(api, path, buffer, size, cursor, topbar_focus, topbar_choice);
        key = api->read_char();

        if (topbar_focus) {
            if (key == KEY_LEFT || key == KEY_RIGHT) {
                topbar_choice = 1 - topbar_choice;
                continue;
            }

            if (key == KEY_DOWN) {
                topbar_focus = 0;
                continue;
            }

            if (key == '\n') {
                if (topbar_choice == 0) {
                    api->clear();
                    if (api->fs_write_file(path, buffer, size) == 0) {
                        api->print("Saved.\n");
                    } else {
                        api->print("Save failed.\n");
                        api->print("Current FS write supports existing file overwrite only.\n");
                    }
                    api->print("Press any key to continue...");
                    (void)api->read_char();
                }
                return;
            }

            continue;
        }

        if (key == KEY_LEFT) {
            editor_move_left(&cursor);
            continue;
        }

        if (key == KEY_RIGHT) {
            editor_move_right(&cursor, size);
            continue;
        }

        if (key == KEY_UP) {
            if (cursor == 0) {
                topbar_focus = 1;
            } else {
                editor_move_up(buffer, size, &cursor);
            }
            continue;
        }

        if (key == KEY_DOWN) {
            editor_move_down(buffer, size, &cursor);
            continue;
        }

        if (key == '\b') {
            editor_backspace(buffer, &size, &cursor);
            continue;
        }

        if (key == '\n') {
            (void)editor_insert(buffer, &size, &cursor, '\n');
            continue;
        }

        if (is_printable_ascii(key)) {
            (void)editor_insert(buffer, &size, &cursor, key);
            continue;
        }
    }
}

void app_main(const struct KernelApi* api) {
    struct FsDirEntry entries[MAX_ENTRIES];
    char current_path[PATH_BUFFER_SIZE];
    usize count;
    usize selected = 0;

    string_copy(current_path, "/", sizeof(current_path));
    count = load_entries(api, current_path, entries);

    for (;;) {
        char c;

        if (selected >= count && count > 0) {
            selected = count - 1;
        }

        draw_browser(api, current_path, entries, count, selected);
        c = api->read_char();

        if (c == 'q' || c == 'Q') {
            api->clear();
            api->print("Returning from FILES.BIN\n");
            return;
        }

        if (c == 'w' || c == 'W') {
            if (selected > 0) {
                selected--;
            }
            continue;
        }

        if (c == 's' || c == 'S') {
            if (selected + 1 < count) {
                selected++;
            }
            continue;
        }

        if (c == 'r' || c == 'R') {
            count = load_entries(api, current_path, entries);
            continue;
        }

        if (c == 'b' || c == 'B') {
            parent_path(current_path);
            count = load_entries(api, current_path, entries);
            selected = 0;
            continue;
        }

        if (c == '\n') {
            char target_path[PATH_BUFFER_SIZE];

            if (count == 0) {
                continue;
            }

            build_child_path(target_path, sizeof(target_path), current_path, entries[selected].name);

            if (entries[selected].is_directory) {
                if (is_dot_name(entries[selected].name)) {
                    count = load_entries(api, current_path, entries);
                    continue;
                }

                if (is_dotdot_name(entries[selected].name)) {
                    parent_path(current_path);
                    count = load_entries(api, current_path, entries);
                    selected = 0;
                    continue;
                }

                string_copy(current_path, target_path, sizeof(current_path));
                count = load_entries(api, current_path, entries);
                selected = 0;
                continue;
            }

            if (has_bin_extension(entries[selected].name)) {
                api->clear();
                api->print("Running ");
                api->print(target_path);
                api->print("...\n");
                if (api->run_bin(target_path) != 0) {
                    api->print("RUN failed.\n");
                }
                count = load_entries(api, current_path, entries);
                continue;
            }

            if (api->run_bin_with_args) {
                api->clear();
                api->print("Opening associated text application for ");
                api->print(target_path);
                api->print("...\n");
                if (api->run_bin_with_args("/SDOS/TERM/TOOLS/OPEN.BIN", target_path) != 0) {
                    api->print("OPEN launch failed.\nPress any key...");
                    (void)api->read_char();
                    count = load_entries(api, current_path, entries);
                    continue;
                }
                return;
            }

            edit_text_file(api, target_path);
            count = load_entries(api, current_path, entries);
        }

        if (c == 'c' || c == 'C') {
            char name[FS_NAME_MAX];
            char target_path[PATH_BUFFER_SIZE];
            if (!prompt_text(api, "Create file name (8.3)", name, sizeof(name))) {
                continue;
            }
            build_child_path(target_path, sizeof(target_path), current_path, name);
            api->clear();
            if (api->fs_write_file(target_path, "", 0) == 0) {
                api->print("Created.\n");
            } else {
                api->print("Create failed.\n");
            }
            api->print("Press any key...");
            (void)api->read_char();
            count = load_entries(api, current_path, entries);
            continue;
        }

        if (c == 'n' || c == 'N') {
            char name[FS_NAME_MAX];
            char target_path[PATH_BUFFER_SIZE];
            if (!prompt_text(api, "New directory name (8.3)", name, sizeof(name))) {
                continue;
            }
            build_child_path(target_path, sizeof(target_path), current_path, name);
            api->clear();
            if (api->fs_mkdir(target_path) == 0) {
                api->print("Directory created.\n");
            } else {
                api->print("MKDIR failed.\n");
            }
            api->print("Press any key...");
            (void)api->read_char();
            count = load_entries(api, current_path, entries);
            continue;
        }

        if ((c == 'x' || c == 'X') && count > 0) {
            char target_path[PATH_BUFFER_SIZE];
            build_child_path(target_path, sizeof(target_path), current_path, entries[selected].name);
            api->clear();
            if (entries[selected].is_directory) {
                if (api->fs_rmdir(target_path) == 0) {
                    api->print("Directory removed.\n");
                } else {
                    api->print("RMDIR failed (not empty?).\n");
                }
            } else {
                if (api->fs_delete_file(target_path) == 0) {
                    api->print("File deleted.\n");
                } else {
                    api->print("DELETE failed.\n");
                }
            }
            api->print("Press any key...");
            (void)api->read_char();
            count = load_entries(api, current_path, entries);
            continue;
        }

        if ((c == 'm' || c == 'M') && count > 0) {
            char new_name[FS_NAME_MAX];
            char old_path[PATH_BUFFER_SIZE];
            char new_path[PATH_BUFFER_SIZE];
            if (!api->fs_rename) {
                api->clear();
                api->print("Rename API unavailable.\n");
                api->print("Press any key...");
                (void)api->read_char();
                continue;
            }
            if (!prompt_text(api, "Rename to (8.3)", new_name, sizeof(new_name))) {
                continue;
            }
            build_child_path(old_path, sizeof(old_path), current_path, entries[selected].name);
            build_child_path(new_path, sizeof(new_path), current_path, new_name);
            api->clear();
            if (api->fs_rename(old_path, new_path) == 0) {
                api->print("Renamed.\n");
            } else {
                api->print("Rename failed.\n");
            }
            api->print("Press any key...");
            (void)api->read_char();
            count = load_entries(api, current_path, entries);
            continue;
        }
    }
}
