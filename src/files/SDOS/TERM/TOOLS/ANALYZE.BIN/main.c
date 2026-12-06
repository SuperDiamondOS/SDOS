#include "user_api.h"

#define ANALYZE_BUFFER_MAX FS_IO_MAX
#define KAPI_FN_COUNT 71
#define KAPI_SLOT_SIZE ((u32)sizeof(void*))
#define KAPI_MAX_OFFSET ((KAPI_FN_COUNT - 1) * KAPI_SLOT_SIZE)

enum RingClass {
    RING_CLASS_0 = 0,
    RING_CLASS_1 = 1,
    RING_CLASS_2 = 2
};

enum ApiGroupId {
    GROUP_CONSOLE = 0,
    GROUP_POWER,
    GROUP_FS,
    GROUP_LOADER,
    GROUP_PROCESS,
    GROUP_LIB,
    GROUP_RTC,
    GROUP_NET_STACK,
    GROUP_NET_RAW,
    GROUP_VIDEO_RAW,
    GROUP_VIDEO_INFO,
    GROUP_GPU_MOUSE,
    GROUP_MEMORY,
    GROUP_COUNT
};

struct GroupMeta {
    int ring;
    const char* title;
};

struct ApiMeta {
    u32 offset;
    int ring;
    int group;
    const char* name;
};

static u8 g_buffer[ANALYZE_BUFFER_MAX];

static const struct GroupMeta g_groups[GROUP_COUNT] = {
    {RING_CLASS_2, "CONSOLE APIs"},
    {RING_CLASS_0, "POWER APIs"},
    {RING_CLASS_2, "FILESYSTEM APIs"},
    {RING_CLASS_2, "LOADER APIs"},
    {RING_CLASS_2, "PROCESS APIs"},
    {RING_CLASS_2, "LIBRARY APIs"},
    {RING_CLASS_1, "RTC APIs"},
    {RING_CLASS_1, "NET STACK APIs"},
    {RING_CLASS_0, "RAW NET DRIVER APIs"},
    {RING_CLASS_0, "VIDEO RAW APIs"},
    {RING_CLASS_1, "VIDEO INFO APIs"},
    {RING_CLASS_1, "GPU/MOUSE APIs"},
    {RING_CLASS_2, "MEMORY APIs"}
};

static const struct ApiMeta g_api_map[KAPI_FN_COUNT] = {
    {0U, RING_CLASS_2, GROUP_CONSOLE, "print"},
    {4U, RING_CLASS_2, GROUP_CONSOLE, "clear"},
    {8U, RING_CLASS_2, GROUP_CONSOLE, "put_char"},
    {12U, RING_CLASS_2, GROUP_CONSOLE, "read_char"},
    {16U, RING_CLASS_2, GROUP_CONSOLE, "read_char_nonblock"},
    {20U, RING_CLASS_2, GROUP_CONSOLE, "set_color"},
    {24U, RING_CLASS_2, GROUP_CONSOLE, "get_color"},
    {28U, RING_CLASS_0, GROUP_POWER, "power_shutdown"},
    {32U, RING_CLASS_0, GROUP_POWER, "power_reboot"},
    {36U, RING_CLASS_0, GROUP_POWER, "power_suspend"},
    {40U, RING_CLASS_0, GROUP_POWER, "power_hibernate"},
    {44U, RING_CLASS_2, GROUP_FS, "fs_read_file"},
    {48U, RING_CLASS_2, GROUP_FS, "fs_write_file"},
    {52U, RING_CLASS_2, GROUP_FS, "fs_append_file"},
    {56U, RING_CLASS_2, GROUP_FS, "fs_delete_file"},
    {60U, RING_CLASS_2, GROUP_FS, "fs_mkdir"},
    {64U, RING_CLASS_2, GROUP_FS, "fs_rmdir"},
    {68U, RING_CLASS_2, GROUP_FS, "fs_rename"},
    {72U, RING_CLASS_2, GROUP_FS, "fs_is_dir"},
    {76U, RING_CLASS_2, GROUP_FS, "fs_is_file"},
    {80U, RING_CLASS_2, GROUP_FS, "fs_get_mount_count"},
    {84U, RING_CLASS_2, GROUP_FS, "fs_get_mount_info"},
    {88U, RING_CLASS_2, GROUP_FS, "fs_list_dir"},
    {92U, RING_CLASS_2, GROUP_LOADER, "run_bin"},
    {96U, RING_CLASS_2, GROUP_LOADER, "run_bin_with_args"},
    {100U, RING_CLASS_2, GROUP_LOADER, "get_command_line"},
    {104U, RING_CLASS_2, GROUP_PROCESS, "proc_spawn"},
    {108U, RING_CLASS_2, GROUP_PROCESS, "proc_kill"},
    {112U, RING_CLASS_2, GROUP_PROCESS, "proc_list"},
    {116U, RING_CLASS_2, GROUP_PROCESS, "proc_getpid"},
    {120U, RING_CLASS_2, GROUP_LIB, "lib_open"},
    {124U, RING_CLASS_2, GROUP_LIB, "lib_get_export"},
    {128U, RING_CLASS_2, GROUP_LIB, "lib_close"},
    {132U, RING_CLASS_1, GROUP_RTC, "rtc_get_time"},
    {136U, RING_CLASS_1, GROUP_RTC, "rtc_set_time"},
    {140U, RING_CLASS_1, GROUP_NET_STACK, "net_get_info"},
    {144U, RING_CLASS_0, GROUP_NET_RAW, "net_send_test"},
    {148U, RING_CLASS_0, GROUP_NET_RAW, "net_poll"},
    {152U, RING_CLASS_1, GROUP_NET_STACK, "net_resolve_host"},
    {156U, RING_CLASS_1, GROUP_NET_STACK, "net_ping_host"},
    {160U, RING_CLASS_1, GROUP_NET_STACK, "net_get_debug"},
    {164U, RING_CLASS_0, GROUP_VIDEO_RAW, "video_set_mode"},
    {168U, RING_CLASS_0, GROUP_VIDEO_RAW, "video_set_mode_ex"},
    {172U, RING_CLASS_1, GROUP_VIDEO_INFO, "video_get_info"},
    {176U, RING_CLASS_0, GROUP_VIDEO_RAW, "video_clear"},
    {180U, RING_CLASS_0, GROUP_VIDEO_RAW, "video_put_pixel"},
    {184U, RING_CLASS_0, GROUP_VIDEO_RAW, "video_fill_rect"},
    {188U, RING_CLASS_2, GROUP_CONSOLE, "video_draw_text"},
    {192U, RING_CLASS_0, GROUP_VIDEO_RAW, "video_set_palette_rgb"},
    {196U, RING_CLASS_0, GROUP_VIDEO_RAW, "video_blit_320x200"},
    {200U, RING_CLASS_1, GROUP_GPU_MOUSE, "mouse_get_state"},
    {204U, RING_CLASS_1, GROUP_GPU_MOUSE, "mouse_set_bounds"},
    {208U, RING_CLASS_1, GROUP_GPU_MOUSE, "gpu_refresh"},
    {212U, RING_CLASS_1, GROUP_GPU_MOUSE, "gpu_get_count"},
    {216U, RING_CLASS_1, GROUP_GPU_MOUSE, "gpu_get_info"},
    {220U, RING_CLASS_1, GROUP_GPU_MOUSE, "gpu_set_active"},
    {224U, RING_CLASS_1, GROUP_NET_STACK, "net_http_get"},
    {228U, RING_CLASS_2, GROUP_LOADER, "term_exec_capture"},
    {232U, RING_CLASS_1, GROUP_NET_STACK, "net_tcp_connect"},
    {236U, RING_CLASS_1, GROUP_NET_STACK, "net_tcp_send"},
    {240U, RING_CLASS_1, GROUP_NET_STACK, "net_tcp_recv"},
    {244U, RING_CLASS_1, GROUP_NET_STACK, "net_tcp_close"},
    {248U, RING_CLASS_2, GROUP_MEMORY, "mem_alloc"},
    {252U, RING_CLASS_2, GROUP_MEMORY, "mem_realloc"},
    {256U, RING_CLASS_2, GROUP_MEMORY, "mem_free"},
    {260U, RING_CLASS_0, GROUP_VIDEO_RAW, "video_blit_rect"},
    {264U, RING_CLASS_0, GROUP_VIDEO_RAW, "video_blit_frame"},
    {268U, RING_CLASS_1, GROUP_GPU_MOUSE, "display_refresh"},
    {272U, RING_CLASS_1, GROUP_GPU_MOUSE, "display_get_count"},
    {276U, RING_CLASS_1, GROUP_GPU_MOUSE, "display_get_info"},
    {280U, RING_CLASS_1, GROUP_GPU_MOUSE, "display_set_active"}
};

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

static const char* skip_spaces(const char* s) {
    while (*s && is_space(*s)) {
        s++;
    }
    return s;
}

static int next_token(char** cursor, char* out, usize out_size) {
    char* p = *cursor;
    usize len = 0;

    p = (char*)skip_spaces(p);
    if (*p == 0) {
        out[0] = 0;
        *cursor = p;
        return 0;
    }

    while (*p && !is_space(*p) && len + 1 < out_size) {
        out[len++] = *p++;
    }
    out[len] = 0;

    while (*p && !is_space(*p)) {
        p++;
    }
    *cursor = p;
    return 1;
}

static void print_u32_dec(const struct KernelApi* api, u32 value) {
    char buf[16];
    usize pos = 0;

    if (value == 0U) {
        api->print("0");
        return;
    }

    while (value > 0U && pos < sizeof(buf)) {
        buf[pos++] = (char)('0' + (value % 10U));
        value /= 10U;
    }

    while (pos > 0U) {
        api->put_char(buf[--pos]);
    }
}

static int has_extension_component(const char* path) {
    usize i = 0;
    usize last_sep = (usize)-1;
    usize last_dot = (usize)-1;

    while (path[i]) {
        if (path[i] == '/' || path[i] == '\\') {
            last_sep = i;
            last_dot = (usize)-1;
        } else if (path[i] == '.') {
            last_dot = i;
        }
        i++;
    }

    return last_dot != (usize)-1 && last_dot > last_sep;
}

static void append_bin_if_missing(char* path, usize max_len) {
    usize len = 0;
    if (has_extension_component(path)) {
        return;
    }
    while (path[len]) {
        len++;
    }
    if (len + 4 >= max_len) {
        return;
    }
    path[len++] = '.';
    path[len++] = 'B';
    path[len++] = 'I';
    path[len++] = 'N';
    path[len] = 0;
}

static void join_path(char* out, usize out_size, const char* dir, const char* name) {
    usize len = 0;
    string_copy(out, dir, out_size);
    while (out[len]) {
        len++;
    }
    string_copy(out + len, name, out_size - len);
}

static int path_exists(const struct KernelApi* api, const char* path) {
    if (!api->fs_is_file) {
        return 1;
    }
    return api->fs_is_file(path) != 0;
}

static int resolve_launch_path(const struct KernelApi* api, const char* program, char* out, usize out_size) {
    static const char* search_roots[] = {
        "/SDOS/TERM/TOOLS/",
        "/SDOS/TERM/GAMES/",
        "/SDOS/TERM/CORE/",
        "/SDOS/TERM/",
        "/SDOS/GUI/APPS/",
        "/SDOS/GUI/GAMES/",
        "/SDOS/GUI/TEST/",
        "/SDOS/GUI/CORE/",
        "/SDOS/GUI/",
        "/SDOS/"
    };
    usize i;

    if (program[0] == '/') {
        string_copy(out, program, out_size);
        append_bin_if_missing(out, out_size);
        return path_exists(api, out);
    }

    for (i = 0; i < sizeof(search_roots) / sizeof(search_roots[0]); i++) {
        join_path(out, out_size, search_roots[i], program);
        append_bin_if_missing(out, out_size);
        if (path_exists(api, out)) {
            return 1;
        }
    }

    join_path(out, out_size, "/SDOS/TERM/TOOLS/", program);
    append_bin_if_missing(out, out_size);
    return 0;
}

static u32 read_u32le(const u8* p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static int decode_call_api_offset(const u8* code, usize size, usize at, u32* out_offset) {
    u8 modrm;
    u8 mod;
    u8 reg;
    u8 rm;
    usize pos;
    u32 disp = 0U;
    int has_disp = 0;

    if (at + 2 >= size || code[at] != 0xFFU) {
        return 0;
    }

    modrm = code[at + 1];
    mod = (u8)(modrm >> 6);
    reg = (u8)((modrm >> 3) & 0x07U);
    rm = (u8)(modrm & 0x07U);
    if (reg != 2U) {
        return 0;
    }
    if (mod == 3U) {
        return 0;
    }

    pos = at + 2;
    if (mod == 0U) {
        if (rm == 4U) {
            u8 sib;
            u8 base;
            if (pos >= size) {
                return 0;
            }
            sib = code[pos++];
            base = (u8)(sib & 0x07U);
            if (base == 5U) {
                if (pos + 4 > size) {
                    return 0;
                }
                disp = read_u32le(code + pos);
                has_disp = 1;
            } else {
                disp = 0U;
                has_disp = 1;
            }
        } else if (rm == 5U) {
            return 0;
        } else {
            disp = 0U;
            has_disp = 1;
        }
    } else if (mod == 1U) {
        if (pos >= size) {
            return 0;
        }
        disp = (u32)(u8)code[pos];
        has_disp = 1;
    } else if (mod == 2U) {
        if (pos + 4 > size) {
            return 0;
        }
        disp = read_u32le(code + pos);
        has_disp = 1;
    }

    if (!has_disp || disp > KAPI_MAX_OFFSET || disp % KAPI_SLOT_SIZE != 0U) {
        return 0;
    }

    *out_offset = disp;
    return 1;
}

static void scan_privileged_opcodes(const u8* code, usize size,
                                    int* out_cli, int* out_hlt, int* out_in_out, int* out_ctrl) {
    usize i;
    int has_cli = 0;
    int has_hlt = 0;
    int has_in_out = 0;
    int has_ctrl = 0;

    for (i = 0; i < size; i++) {
        u8 op = code[i];
        if (op == 0xFAU) {
            has_cli = 1;
        } else if (op == 0xF4U) {
            has_hlt = 1;
        } else if (op == 0xE4U || op == 0xE5U || op == 0xE6U || op == 0xE7U ||
                   op == 0xECU || op == 0xEDU || op == 0xEEU || op == 0xEFU) {
            has_in_out = 1;
        } else if (op == 0x0FU && i + 1 < size) {
            u8 op2 = code[i + 1];
            if (op2 == 0x20U || op2 == 0x21U || op2 == 0x22U || op2 == 0x23U) {
                has_ctrl = 1;
            } else if (op2 == 0x01U && i + 2 < size) {
                u8 modrm = code[i + 2];
                u8 ext = (u8)((modrm >> 3) & 0x07U);
                if (ext == 0U || ext == 1U || ext == 2U || ext == 3U || ext == 7U) {
                    has_ctrl = 1;
                }
            }
        }
    }

    *out_cli = has_cli;
    *out_hlt = has_hlt;
    *out_in_out = has_in_out;
    *out_ctrl = has_ctrl;
}

static void print_usage(const struct KernelApi* api) {
    api->print("Usage: ANALYZE <path-to-bin>\n");
    api->print("Examples:\n");
    api->print("  ANALYZE /SDOS/TERM/TOOLS/CLOCK.BIN\n");
    api->print("  ANALYZE FILES.BIN\n");
}

static void print_arm_analysis(const struct KernelApi* api,const u8* file,usize size) {
    u32 svc=0,cp15=0,wait=0,indirect=0,words=0;
    if(size<52)return;
    u32 table=read_u32le(file+32);u32 stride=file[46]|((u32)file[47]<<8),count=file[48]|((u32)file[49]<<8);
    if(stride<40||table>size||count>(size-table)/stride){api->print("Invalid ELF section table.\n");return;}
    for(u32 section=0;section<count;section++) {
        const u8* s=file+table+section*stride;
        if(!(read_u32le(s+8)&4)||read_u32le(s+4)!=1)continue;
        u32 offset=read_u32le(s+16),length=read_u32le(s+20);
        if(offset>size||length>size-offset){api->print("Truncated executable section.\n");return;}
        for(u32 at=0;at+4<=length;at+=4) {
            u32 ins=read_u32le(file+offset+at);words++;
            if((ins&0x0f000000U)==0x0f000000U&&(ins>>28)!=15)svc++;
            if((ins&0x0f000f10U)==0x0e000f10U)cp15++;
            if((ins&0x0fffffffU)==0x0320f003U)wait++;
            if((ins&0x0ffffff0U)==0x012fff30U)indirect++;
        }
    }
    api->print("ANALYSIS: ARM32 ELF (A32 instruction heuristic)\n");
    api->print("ARM uses privilege modes, not x86 rings.\nInstructions scanned: ");print_u32_dec(api,words);
    api->print("\nCP15 system register instructions: ");print_u32_dec(api,cp15);
    api->print("\nSVC supervisor calls: ");print_u32_dec(api,svc);
    api->print("\nWFI instructions: ");print_u32_dec(api,wait);
    api->print("\nIndirect calls: ");print_u32_dec(api,indirect);
    api->print("\nIndirect KernelApi targets cannot be proven by this scan.\nLiteral pools may cause false positives; this is not a security check.\n");
}
static void print_analysis(const struct KernelApi* api, const char* path, const u8* code, usize size) {
    if(size>=52&&read_u32le(code)==0x464c457fU&&code[4]==1&&code[5]==1&&code[18]==40&&code[19]==0) {
        print_arm_analysis(api,code,size);return;
    }
#ifdef SDOS_ARM32
    api->print("ANALYZE: target is not an ARM32 ELF executable.\n");return;
#endif
    u8 used_api[KAPI_FN_COUNT];
    u8 group_used[GROUP_COUNT];
    int has_any_ring[3] = {0, 0, 0};
    int has_any = 0;
    int has_cli = 0;
    int has_hlt = 0;
    int has_in_out = 0;
    int has_ctrl = 0;
    usize i;

    for (i = 0; i < KAPI_FN_COUNT; i++) {
        used_api[i] = 0;
    }
    for (i = 0; i < GROUP_COUNT; i++) {
        group_used[i] = 0;
    }

    for (i = 0; i + 1 < size; i++) {
        u32 offset;
        if (decode_call_api_offset(code, size, i, &offset)) {
            u32 index = offset / KAPI_SLOT_SIZE;
            if (index < KAPI_FN_COUNT) {
                used_api[index] = 1;
                group_used[g_api_map[index].group] = 1;
                has_any_ring[g_api_map[index].ring] = 1;
                has_any = 1;
            }
        }
    }

    scan_privileged_opcodes(code, size, &has_cli, &has_hlt, &has_in_out, &has_ctrl);

    api->print("ANALYSIS:\n");
    api->print("Target: ");
    api->print(path);
    api->print("\nSize: ");
    print_u32_dec(api, (u32)size);
    api->print(" bytes\n");
    api->print("Mode: static heuristic scan of call offsets/opcodes\n");

    for (i = 0; i < 3U; i++) {
        usize g;
        int printed_ring_header = 0;
        if (!has_any_ring[i]) {
            continue;
        }
        api->print(i == 0U ? "RING 0:\n" : (i == 1U ? "RING 1:\n" : "RING 2:\n"));
        printed_ring_header = 1;
        for (g = 0; g < GROUP_COUNT; g++) {
            usize a;
            int printed_group = 0;
            if (g_groups[g].ring != (int)i || !group_used[g]) {
                continue;
            }
            api->print("  ");
            api->print(g_groups[g].title);
            api->print("\n");
            for (a = 0; a < KAPI_FN_COUNT; a++) {
                if (!used_api[a]) {
                    continue;
                }
                if (g_api_map[a].group != (int)g || g_api_map[a].ring != (int)i) {
                    continue;
                }
                api->print("    - ");
                api->print(g_api_map[a].name);
                api->print("\n");
                printed_group = 1;
            }
            if (!printed_group) {
                api->print("    - (none)\n");
            }
        }
        if (!printed_ring_header) {
            api->print("  - (none)\n");
        }
    }

    if (!has_any) {
        api->print("No KernelApi call offsets detected via static scan.\n");
    }

    if (has_cli || has_hlt || has_in_out || has_ctrl) {
        api->print("RING 0 INSTRUCTIONS:\n");
        if (has_cli) {
            api->print("  - CLI detected\n");
        }
        if (has_hlt) {
            api->print("  - HLT detected\n");
        }
        if (has_in_out) {
            api->print("  - IN/OUT port I/O detected\n");
        }
        if (has_ctrl) {
            api->print("  - Control register or descriptor-table ops detected\n");
        }
    }
}

void app_main(const struct KernelApi* api) {
    char cmdline[128];
    char path_token[128];
    char resolved_path[128];
    char* cursor;
    usize file_size = 0;

    if (!api->fs_read_file) {
        api->print("ANALYZE requires filesystem read API.\n");
        return;
    }

    string_copy(cmdline, api->get_command_line ? api->get_command_line() : "", sizeof(cmdline));
    cursor = cmdline;

    if (!next_token(&cursor, path_token, sizeof(path_token)) || strings_equal_ci(path_token, "?")) {
        print_usage(api);
        return;
    }

    if (!resolve_launch_path(api, path_token, resolved_path, sizeof(resolved_path))) {
        if (path_token[0] == '/') {
            string_copy(resolved_path, path_token, sizeof(resolved_path));
        } else {
            string_copy(resolved_path, "/SDOS/", sizeof(resolved_path));
            string_copy(resolved_path + 6, path_token, sizeof(resolved_path) - 6);
        }
        append_bin_if_missing(resolved_path, sizeof(resolved_path));
    }

    u8* buffer=g_buffer;usize capacity=sizeof(g_buffer);
    if(api->fs_get_file_size&&api->mem_alloc&&!api->fs_get_file_size(resolved_path,&file_size)&&file_size>capacity) {
        if(file_size>16U*1024*1024||(buffer=api->mem_alloc(file_size))==0){api->print("ANALYZE: insufficient memory or file too large.\n");return;}
        capacity=file_size;
    }
    if (api->fs_read_file(resolved_path, buffer, capacity, &file_size) != 0) {
        api->print("ANALYZE failed to read: ");
        api->print(resolved_path);
        api->print("\n");
        if(buffer!=g_buffer)api->mem_free(buffer);
        return;
    }

    if (file_size == 0U) {
        api->print("ANALYZE: file is empty.\n");
        return;
    }

    print_analysis(api, resolved_path, buffer, file_size);
    if(buffer!=g_buffer)api->mem_free(buffer);
}
