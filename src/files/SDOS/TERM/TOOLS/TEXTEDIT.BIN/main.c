#include "user_api.h"

#define TEXTEDIT_BUFFER_SIZE 65536U
#define EDITOR_ROWS 18U
#define EDITOR_COLS 78U
#define PATH_BUFFER_SIZE 512U
#define CTRL_S 19

static char g_buffer[TEXTEDIT_BUFFER_SIZE];
static char g_path[PATH_BUFFER_SIZE];

static void copy_string(char* dst, const char* src, usize cap) {
    usize i = 0;

    if (!dst || cap == 0U) {
        return;
    }
    while (src && src[i] && i + 1U < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
}

static int is_space(char c) {
    return c == ' ' || c == '\t';
}

static int is_printable_ascii(char c) {
    return c >= 32 && c <= 126;
}

static int next_token(char** cursor, char* out, usize cap) {
    char* p;
    usize length = 0;
    usize i;
    char quote = 0;

    if (!cursor || !*cursor || !out || cap == 0U) {
        return 0;
    }
    out[0] = 0;
    p = *cursor;
    while (*p && is_space(*p)) {
        p++;
    }
    if (*p == 0) {
        *cursor = p;
        return 0;
    }
    if (*p == '"' || *p == '\'') {
        quote = *p++;
    }
    while (p[length] && (quote ? p[length] != quote : !is_space(p[length]))) {
        length++;
    }
    if (length == 0U || length >= cap ||
        (quote && (p[length] != quote ||
                   (p[length + 1U] && !is_space(p[length + 1U]))))) {
        return 0;
    }
    for (i = 0; i < length; i++) {
        out[i] = p[i];
    }
    out[length] = 0;
    *cursor = p + length + (quote ? 1U : 0U);
    return 1;
}

static void print_uint(const struct KernelApi* api, usize value) {
    char digits[16];
    usize length = 0;

    if (value == 0U) {
        api->put_char('0');
        return;
    }
    while (value > 0U && length < sizeof(digits)) {
        digits[length++] = (char)('0' + (value % 10U));
        value /= 10U;
    }
    while (length > 0U) {
        api->put_char(digits[--length]);
    }
}

static void print_clipped(const struct KernelApi* api, const char* text, usize width) {
    usize i = 0;

    while (text && text[i] && i < width) {
        api->put_char(text[i++]);
    }
}

static usize line_start(const char* text, usize cursor) {
    while (cursor > 0U && text[cursor - 1U] != '\n') {
        cursor--;
    }
    return cursor;
}

static usize line_end(const char* text, usize length, usize start) {
    while (start < length && text[start] != '\n') {
        start++;
    }
    return start;
}

static usize cursor_line(const char* text, usize cursor) {
    usize line = 0;
    usize i;

    for (i = 0; i < cursor; i++) {
        if (text[i] == '\n') {
            line++;
        }
    }
    return line;
}

static usize cursor_column(const char* text, usize cursor) {
    return cursor - line_start(text, cursor);
}

static usize line_count(const char* text, usize length) {
    usize count = 1U;
    usize i;

    for (i = 0; i < length; i++) {
        if (text[i] == '\n') {
            count++;
        }
    }
    return count;
}

static usize line_offset(const char* text, usize length, usize wanted_line) {
    usize line = 0;
    usize i = 0;

    while (i < length && line < wanted_line) {
        if (text[i++] == '\n') {
            line++;
        }
    }
    return i;
}

static void print_editor_line(const struct KernelApi* api, usize start, usize end,
                              usize cursor, usize left_col) {
    usize column = 0;
    usize position = start + left_col;
    usize cursor_column = cursor - start;

    while (position < end && column < EDITOR_COLS) {
        char c;

        if (position == cursor && cursor_column >= left_col && column < EDITOR_COLS) {
            api->put_char('|');
            column++;
            if (column >= EDITOR_COLS) {
                break;
            }
        }

        c = g_buffer[position++];
        if (c == '\r') {
            continue;
        }
        if (c == '\t') {
            usize spaces = 4U - (column % 4U);
            while (spaces-- > 0U && column < EDITOR_COLS) {
                api->put_char(' ');
                column++;
            }
        } else {
            api->put_char(is_printable_ascii(c) ? c : '.');
            column++;
        }
    }

    if (cursor == end && cursor_column >= left_col && column < EDITOR_COLS) {
        api->put_char('|');
    }
}

static void draw_editor(const struct KernelApi* api, usize length, usize cursor,
                        usize top_line, usize left_col, int topbar_focus,
                        int topbar_choice, int dirty) {
    usize row;
    usize total_lines = line_count(g_buffer, length);
    usize last_visible_line = top_line + EDITOR_ROWS;
    usize start = line_offset(g_buffer, length, top_line);

    if (last_visible_line > total_lines) {
        last_visible_line = total_lines;
    }

    api->clear();
    if (topbar_focus) {
        api->print("TEXTEDIT: LEFT/RIGHT select  ENTER confirm  DOWN edit  Ctrl+S save\n");
    } else {
        api->print("TEXTEDIT: arrows move/scroll  Ctrl+S save  ESC quits\n");
    }
    if (topbar_choice == 0) {
        api->print(topbar_focus ? ">> SAVE <<   [QUIT]\n" : "[SAVE]   [QUIT]\n");
    } else {
        api->print(topbar_focus ? "[SAVE]   >> QUIT <<\n" : "[SAVE]   [QUIT]\n");
    }
    api->print("File: ");
    print_clipped(api, g_path, 70U);
    api->print("\nLine ");
    print_uint(api, cursor_line(g_buffer, cursor) + 1U);
    api->put_char('/');
    print_uint(api, total_lines);
    api->print(" Col ");
    print_uint(api, cursor_column(g_buffer, cursor) + 1U);
    api->print(" Size ");
    print_uint(api, length);
    api->print(" View ");
    print_uint(api, top_line + 1U);
    api->put_char('-');
    print_uint(api, last_visible_line);
    api->print(dirty ? " *\n" : "\n");
    api->print("------------------------------------------------------------------------------\n");

    for (row = 0; row < EDITOR_ROWS; row++) {
        usize end;

        if (start > length) {
            if (row + 1U < EDITOR_ROWS) {
                api->put_char('\n');
            }
            continue;
        }
        end = line_end(g_buffer, length, start);
        print_editor_line(api, start, end, cursor, left_col);
        if (row + 1U < EDITOR_ROWS) {
            api->put_char('\n');
        }
        if (end >= length) {
            start = length + 1U;
        } else {
            start = end + 1U;
        }
    }
}

static void ensure_cursor_visible(usize length, usize cursor, usize* top_line) {
    usize line = cursor_line(g_buffer, cursor);

    if (line < *top_line) {
        *top_line = line;
    } else if (line >= *top_line + EDITOR_ROWS) {
        *top_line = line - EDITOR_ROWS + 1U;
    }
    (void)length;
}

static void ensure_cursor_column_visible(usize cursor, usize* left_col) {
    usize column = cursor_column(g_buffer, cursor);

    if (column < *left_col) {
        *left_col = column;
    } else if (column >= *left_col + EDITOR_COLS - 1U) {
        *left_col = column - EDITOR_COLS + 2U;
    }
}

static int editor_insert(usize* length, usize* cursor, char value) {
    usize i;

    if (*length + 1U >= TEXTEDIT_BUFFER_SIZE) {
        return 0;
    }
    for (i = *length; i > *cursor; i--) {
        g_buffer[i] = g_buffer[i - 1U];
    }
    g_buffer[*cursor] = value;
    (*cursor)++;
    (*length)++;
    g_buffer[*length] = 0;
    return 1;
}

static void editor_backspace(usize* length, usize* cursor) {
    usize i;

    if (*cursor == 0U || *length == 0U) {
        return;
    }
    for (i = *cursor - 1U; i + 1U < *length; i++) {
        g_buffer[i] = g_buffer[i + 1U];
    }
    (*cursor)--;
    (*length)--;
    g_buffer[*length] = 0;
}

static void editor_move_up(usize* cursor) {
    usize current_start = line_start(g_buffer, *cursor);
    usize previous_end;
    usize previous_start;
    usize column;

    if (current_start == 0U) {
        return;
    }
    previous_end = current_start - 1U;
    previous_start = line_start(g_buffer, previous_end);
    column = *cursor - current_start;
    if (column > previous_end - previous_start) {
        column = previous_end - previous_start;
    }
    *cursor = previous_start + column;
}

static void editor_move_down(usize length, usize* cursor) {
    usize current_start = line_start(g_buffer, *cursor);
    usize current_end = line_end(g_buffer, length, current_start);
    usize next_start;
    usize next_end;
    usize column = *cursor - current_start;

    if (current_end >= length) {
        return;
    }
    next_start = current_end + 1U;
    next_end = line_end(g_buffer, length, next_start);
    if (column > next_end - next_start) {
        column = next_end - next_start;
    }
    *cursor = next_start + column;
}

static void show_error(const struct KernelApi* api, const char* message) {
    api->clear();
    api->print(message);
    api->print("\nPress any key to continue...");
    (void)api->read_char();
}

static int save_file(const struct KernelApi* api, usize length, int* dirty) {
    if (api->fs_write_file(g_path, g_buffer, length) != 0) {
        show_error(api, "TEXTEDIT: save failed");
        return 0;
    }
    *dirty = 0;
    return 1;
}

void app_main(const struct KernelApi* api) {
    char command_line[PATH_BUFFER_SIZE];
    char* cursor_arg;
    usize length = 0;
    usize cursor = 0;
    usize top_line = 0;
    usize left_col = 0;
    int topbar_focus = 0;
    int topbar_choice = 0;
    int dirty = 0;

    command_line[0] = 0;
    g_path[0] = 0;
    if (api->get_command_line) {
        copy_string(command_line, api->get_command_line(), sizeof(command_line));
    }
    cursor_arg = command_line;
    if (!next_token(&cursor_arg, g_path, sizeof(g_path)) || (g_path[0] != '/' && g_path[0] != '~')) {
        show_error(api, "Usage: TEXTEDIT /path/to/file");
        return;
    }
    if (!api->fs_read_file || !api->fs_write_file ||
        api->fs_read_file(g_path, g_buffer, sizeof(g_buffer) - 1U, &length) != 0) {
        show_error(api, "TEXTEDIT: could not read file");
        return;
    }
    g_buffer[length] = 0;
    cursor = 0;
    top_line = 0;
    left_col = 0;

    for (;;) {
        char key;

        ensure_cursor_visible(length, cursor, &top_line);
        ensure_cursor_column_visible(cursor, &left_col);
        draw_editor(api, length, cursor, top_line, left_col,
                    topbar_focus, topbar_choice, dirty);
        key = api->read_char();

        if ((u8)key == CTRL_S) {
            (void)save_file(api, length, &dirty);
            continue;
        }

        if (topbar_focus) {
            if (key == KEY_LEFT || key == KEY_RIGHT) {
                topbar_choice = 1 - topbar_choice;
            } else if (key == KEY_DOWN) {
                topbar_focus = 0;
            } else if (key == '\n') {
                if (topbar_choice == 0) {
                    (void)save_file(api, length, &dirty);
                    topbar_focus = 0;
                    continue;
                }
                return;
            }
            continue;
        }

        if (key == 27) {
            return;
        }
        if (key == KEY_LEFT) {
            if (cursor > 0U) {
                cursor--;
            }
        } else if (key == KEY_RIGHT) {
            if (cursor < length) {
                cursor++;
            }
        } else if (key == KEY_UP) {
            if (line_start(g_buffer, cursor) == 0U) {
                topbar_focus = 1;
            } else {
                editor_move_up(&cursor);
            }
        } else if (key == KEY_DOWN) {
            editor_move_down(length, &cursor);
        } else if (key == '\b') {
            if (cursor > 0U && length > 0U) {
                editor_backspace(&length, &cursor);
                dirty = 1;
            }
        } else if (key == '\n') {
            if (editor_insert(&length, &cursor, '\n')) {
                dirty = 1;
            }
        } else if (is_printable_ascii(key)) {
            if (editor_insert(&length, &cursor, key)) {
                dirty = 1;
            }
        }
    }
}
