#include "user_api.h"

#define COMMAND_MAX 1024U
#define PATH_MAX 256U

static char g_command[COMMAND_MAX];
static char g_text_path[PATH_MAX];
static char g_gui_path[PATH_MAX];
static u8 g_text_font[FONT_TEXT_BYTES];
static u8 g_gui_font[FONT_GUI_BYTES];

static char upper(char c) {
    return c >= 'a' && c <= 'z' ? (char)(c - ('a' - 'A')) : c;
}

static int equal_ci(const char* a, const char* b) {
    usize i = 0U;
    while (a[i] && b[i] && upper(a[i]) == upper(b[i])) i++;
    return a[i] == 0 && b[i] == 0;
}

static void copy_string(char* out, usize capacity, const char* source) {
    usize i = 0U;
    if (!out || capacity == 0U) return;
    while (source && source[i] && i + 1U < capacity) {
        out[i] = source[i];
        i++;
    }
    out[i] = 0;
}

static int next_arg(const char** cursor, char* out, usize capacity) {
    const char* p = *cursor;
    usize length = 0U;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == 0) {
        *cursor = p;
        return 0;
    }
    while (p[length] && p[length] != ' ' && p[length] != '\t') length++;
    if (length + 1U > capacity) return -1;
    for (usize i = 0U; i < length; i++) out[i] = p[i];
    out[length] = 0;
    *cursor = p + length;
    return 1;
}

static void print_help(const struct KernelApi* api) {
    api->print("FONT EXPORT -T /TEXT.FNT -G /GUI.FNT\n");
    api->print("FONT IMPORT -T /TEXT.FNT -G /GUI.FNT\n");
    api->print("-T selects the 8192-byte VGA text font; -G selects the 2048-byte GUI font.\n");
}

static int export_font(const struct KernelApi* api, int kind,
                       const char* path, usize expected_size) {
    usize size = 0U;
    const void* data = api->font_get_data(kind, &size);
    if (!data || size != expected_size) return -1;
    return api->fs_write_file(path, data, size);
}

static int import_font(const struct KernelApi* api, int kind,
                       const char* path, u8* buffer, usize expected_size) {
    usize file_size = 0U;
    usize loaded = 0U;
    if (!api->fs_get_file_size ||
        api->fs_get_file_size(path, &file_size) != 0 ||
        file_size != expected_size) return -1;
    if (api->fs_read_file(path, buffer, expected_size, &loaded) != 0 ||
        loaded != expected_size) return -1;
    return api->font_set_data(kind, buffer, loaded);
}

void app_main(const struct KernelApi* api) {
    const char* cursor;
    char arg[PATH_MAX];
    int importing;
    int have_text = 0;
    int have_gui = 0;

    if (!api || !api->get_command_line || !api->font_get_data ||
        !api->font_set_data || !api->fs_read_file || !api->fs_write_file) {
        return;
    }
    copy_string(g_command, sizeof(g_command), api->get_command_line());
    cursor = g_command;
    if (next_arg(&cursor, arg, sizeof(arg)) <= 0) {
        print_help(api);
        return;
    }
    if (equal_ci(arg, "IMPORT") || equal_ci(arg, "IMPORT-T")) {
        importing = 1;
        if (equal_ci(arg, "IMPORT-T")) {
            if (next_arg(&cursor, g_text_path, sizeof(g_text_path)) <= 0) {
                print_help(api);
                return;
            }
            have_text = 1;
        }
    } else if (equal_ci(arg, "EXPORT") || equal_ci(arg, "EXPORT-T")) {
        importing = 0;
        if (equal_ci(arg, "EXPORT-T")) {
            if (next_arg(&cursor, g_text_path, sizeof(g_text_path)) <= 0) {
                print_help(api);
                return;
            }
            have_text = 1;
        }
    } else {
        print_help(api);
        return;
    }

    while (next_arg(&cursor, arg, sizeof(arg)) > 0) {
        if (equal_ci(arg, "-T")) {
            if (next_arg(&cursor, g_text_path, sizeof(g_text_path)) <= 0) break;
            have_text = 1;
        } else if (equal_ci(arg, "-G")) {
            if (next_arg(&cursor, g_gui_path, sizeof(g_gui_path)) <= 0) break;
            have_gui = 1;
        } else {
            print_help(api);
            return;
        }
    }
    if (!have_text && !have_gui) {
        print_help(api);
        return;
    }

    if (have_text) {
        int result = importing
            ? import_font(api, FONT_KIND_TEXT, g_text_path, g_text_font,
                          sizeof(g_text_font))
            : export_font(api, FONT_KIND_TEXT, g_text_path, FONT_TEXT_BYTES);
        api->print(result == 0 ? "Text font OK: " : "Text font failed: ");
        api->print(g_text_path);
        api->print("\n");
    }
    if (have_gui) {
        int result = importing
            ? import_font(api, FONT_KIND_GUI, g_gui_path, g_gui_font,
                          sizeof(g_gui_font))
            : export_font(api, FONT_KIND_GUI, g_gui_path, FONT_GUI_BYTES);
        api->print(result == 0 ? "GUI font OK: " : "GUI font failed: ");
        api->print(g_gui_path);
        api->print("\n");
    }
}
