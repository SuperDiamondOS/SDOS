#include "user_api.h"

#define DD_COMMAND_MAX 1024U
#define DD_PATH_MAX 128U
#define DD_BLOCK_MAX 4096U
#define DD_BATCH_MAX 65536U

static char g_command_line[DD_COMMAND_MAX];
static char g_input_path[DD_PATH_MAX];
static char g_output_path[DD_PATH_MAX];
static u8 g_block[DD_BLOCK_MAX];
static u8 g_batch[DD_BATCH_MAX];

static usize string_length(const char* s) {
    usize length = 0;
    while (s && s[length]) {
        length++;
    }
    return length;
}

static void string_copy(char* dst, const char* src, usize capacity) {
    usize i = 0;
    if (!dst || capacity == 0U) {
        return;
    }
    while (src && src[i] && i + 1U < capacity) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
}

static void print_uint(const struct KernelApi* api, u32 value) {
    char digits[12];
    usize length = 0;
    if (value == 0U) {
        api->print("0");
        return;
    }
    while (value > 0U && length < sizeof(digits)) {
        digits[length++] = (char)('0' + (value % 10U));
        value /= 10U;
    }
    while (length > 0U) {
        char one[2];
        one[0] = digits[--length];
        one[1] = 0;
        api->print(one);
    }
}

static const char* skip_spaces(const char* text) {
    while (text && (*text == ' ' || *text == '\t')) {
        text++;
    }
    return text;
}

static int parse_u32(const char* text, u32* out) {
    u32 value = 0;
    int found = 0;

    if (!text || !out) {
        return 0;
    }
    while (*text >= '0' && *text <= '9') {
        found = 1;
        if (value > 0xFFFFFFFFU / 10U) {
            return 0;
        }
        value = value * 10U + (u32)(*text - '0');
        text++;
    }
    if (*text == 'k' || *text == 'K') {
        if (!found || value > 0xFFFFFFFFU / 1024U) {
            return 0;
        }
        value *= 1024U;
        text++;
    } else if (*text == 'm' || *text == 'M') {
        if (!found || value > 0xFFFFFFFFU / (1024U * 1024U)) {
            return 0;
        }
        value *= 1024U * 1024U;
        text++;
    }
    if (!found || *text != 0) {
        return 0;
    }
    *out = value;
    return 1;
}

static int next_argument(const char** cursor, char* out, usize capacity) {
    const char* p = skip_spaces(*cursor);
    usize length = 0;

    if (!p || *p == 0) {
        *cursor = p;
        return 0;
    }
    while (p[length] && p[length] != ' ' && p[length] != '\t') {
        length++;
    }
    if (length + 1U > capacity) {
        return -1;
    }
    for (usize i = 0; i < length; i++) {
        out[i] = p[i];
    }
    out[length] = 0;
    *cursor = p + length;
    return 1;
}

static int split_assignment(const char* argument, char* key, usize key_capacity,
                            char* value, usize value_capacity) {
    usize i = 0;
    usize value_length;

    while (argument[i] && argument[i] != '=') {
        i++;
    }
    if (argument[i] !=  '=' || i + 1U > key_capacity) {
        return 0;
    }
    for (usize k = 0; k < i; k++) {
        key[k] = argument[k];
    }
    key[i] = 0;
    value_length = string_length(argument + i + 1U);
    if (value_length + 1U > value_capacity) {
        return 0;
    }
    string_copy(value, argument + i + 1U, value_capacity);
    return 1;
}

static int strings_equal(const char* a, const char* b) {
    usize i = 0;
    while (a[i] && b[i]) {
        if (a[i] != b[i]) {
            return 0;
        }
        i++;
    }
    return a[i] == 0 && b[i] == 0;
}

static void show_help(const struct KernelApi* api) {
    api->print("Usage: DD if=/dev/zero|/dev/urandom of=/path bs=4096 count=10\n");
    api->print("       bs accepts bytes, K, or M suffixes; count is required for devices.\n");
}

void app_main(const struct KernelApi* api) {
    const char* cursor;
    char argument[DD_COMMAND_MAX];
    char key[16];
    char value[DD_COMMAND_MAX];
    u32 block_size = 512U;
    u32 count = 1U;
    u32 block_index;
    usize batch_size = 0;
    u32 batch_blocks = 0;
    int have_count = 0;
    int have_output = 0;

    if (!api || !api->get_command_line || !api->fs_read_file ||
        !api->fs_write_file || !api->fs_append_file) {
        api->print("DD APIs unavailable.\n");
        return;
    }

    g_input_path[0] = 0;
    g_output_path[0] = 0;
    g_command_line[0] = 0;
    string_copy(g_command_line, api->get_command_line(), sizeof(g_command_line));
    cursor = g_command_line;

    while (1) {
        int result = next_argument(&cursor, argument, sizeof(argument));
        if (result == 0) {
            break;
        }
        if (result < 0 || !split_assignment(argument, key, sizeof(key), value, sizeof(value))) {
            show_help(api);
            return;
        }
        if (strings_equal(key, "if")) {
            string_copy(g_input_path, value, sizeof(g_input_path));
        } else if (strings_equal(key, "of")) {
            string_copy(g_output_path, value, sizeof(g_output_path));
            have_output = 1;
        } else if (strings_equal(key, "bs")) {
            if (!parse_u32(value, &block_size) || block_size == 0U || block_size > DD_BLOCK_MAX) {
                api->print("DD: bs must be between 1 and 4096 bytes.\n");
                return;
            }
        } else if (strings_equal(key, "count")) {
            if (!parse_u32(value, &count)) {
                api->print("DD: invalid count.\n");
                return;
            }
            have_count = 1;
        } else if (!strings_equal(key, "status")) {
            api->print("DD: unknown option.\n");
            show_help(api);
            return;
        }
    }

    if (!have_output) {
        show_help(api);
        return;
    }
    if (g_input_path[0] == 0) {
        string_copy(g_input_path, "/dev/zero", sizeof(g_input_path));
    }
    if ((strings_equal(g_input_path, "/dev/zero") ||
         strings_equal(g_input_path, "/dev/urandom")) && !have_count) {
        api->print("DD: count is required when reading /dev/zero or /dev/urandom.\n");
        return;
    }
    if (g_output_path[0] != '/' || strings_equal(g_output_path, "/dev/zero") ||
        strings_equal(g_output_path, "/dev/urandom")) {
        api->print("DD: output must be a writable filesystem path.\n");
        return;
    }

    /* Start with an empty destination, then append each block like real dd. */
    if (api->fs_write_file(g_output_path, g_block, 0U) != 0) {
        api->print("DD: cannot create or truncate output file.\n");
        return;
    }

    for (block_index = 0; block_index < count; block_index++) {
        usize got = 0;
        usize i;
        if (api->fs_read_file(g_input_path, g_block, block_size, &got) != 0) {
            api->print("DD: input read failed.\n");
            return;
        }
        for (i = got; i < block_size; i++) {
            g_block[i] = 0;
        }
        if (batch_size + block_size > sizeof(g_batch)) {
            if (api->fs_append_file(g_output_path, g_batch, batch_size) != 0) {
                api->print("DD: output write failed after ");
                print_uint(api, block_index - batch_blocks);
                api->print(" blocks.\n");
                return;
            }
            batch_size = 0;
            batch_blocks = 0;
        }
        for (i = 0; i < block_size; i++) {
            g_batch[batch_size + i] = g_block[i];
        }
        batch_size += block_size;
        batch_blocks++;

        if (batch_size == sizeof(g_batch) || block_index + 1U == count) {
            if (api->fs_append_file(g_output_path, g_batch, batch_size) != 0) {
                api->print("DD: output write failed after ");
                print_uint(api, block_index + 1U - batch_blocks);
                api->print(" blocks.\n");
                return;
            }
            batch_size = 0;
            batch_blocks = 0;
        }
        if (((block_index + 1U) % 16U) == 0U) {
            api->print("DD: copied ");
            print_uint(api, block_index + 1U);
            api->print(" blocks...\n");
        }
    }

    api->print("DD: copied ");
    print_uint(api, count);
    api->print(" blocks of ");
    print_uint(api, block_size);
    api->print(" bytes.\n");
}
