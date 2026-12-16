/* SYMLOOK: resolve code addresses with an .SDSYM symbol file.

   SYMLOOK <file.SDSYM|program path> <address> [address ...]

   Addresses are hex (0x optional) and use the numbers a crash report prints:
   image offsets for relocatable (x86_64) images, absolute addresses for
   fixed-address (i686) apps. A program path such as /SDOS/PROGRAMS/X.BIN is
   mapped to /SDOS/SYMBOLS/PROGRAMS/X.BIN.SDSYM.

   For each address it prints the function and source line, the inline call
   chain, the nearest ELF symbol, and the parameters/locals visible there with
   their DWARF locations (register, frame offset, or address). The file is
   streamed, so symbol files of any size work in a few KiB of memory. */
#include "user_api.h"

#define MAX_ADDRESSES 8
#define MAX_VARS 24
#define MAX_INLINE 6
#define TEXT 160

static const struct KernelApi* api;

struct Var { char kind; char text[TEXT]; };
struct Lookup {
    usize address;
    /* function */
    int have_fn; usize fn_low, fn_high; char fn[TEXT]; char fn_decl[32];
    struct Var vars[MAX_VARS]; int var_count;
    char inl[MAX_INLINE][TEXT]; int inl_count;
    /* symbol */
    int have_sym; usize sym_value, sym_size; char sym[TEXT];
    /* line */
    int have_line; usize line_address; unsigned line_file, line, column;
    char file[TEXT]; char fn_file[TEXT]; unsigned fn_file_id;
};
static struct Lookup lookups[MAX_ADDRESSES];
static int lookup_count;
static int relocatable;

static void out(const char* s) { api->print(s); }
static void out_hex(usize v) {
    char text[2 + sizeof(usize) * 2 + 1], rev[sizeof(usize) * 2]; unsigned n = 0;
    do { rev[n++] = "0123456789abcdef"[v & 15U]; v >>= 4; } while (v && n < sizeof(rev));
    text[0] = '0'; text[1] = 'x';
    for (unsigned i = 0; i < n; i++) text[2 + i] = rev[n - 1 - i];
    text[2 + n] = 0; out(text);
}
static void out_dec(unsigned v) {
    char text[12]; int n = 11; text[11] = 0;
    do { text[--n] = (char)('0' + v % 10U); v /= 10U; } while (v && n);
    out(text + n);
}
static int parse_hex(const char* s, usize* value) {
    usize v = 0; int digits = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    for (; *s; s++, digits++) {
        char c = *s; unsigned d;
        if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
        else return -1;
        v = (v << 4) | d;
    }
    *value = v; return digits ? 0 : -1;
}
static unsigned parse_dec(const char* s) { unsigned v = 0; while (*s >= '0' && *s <= '9') v = v * 10U + (unsigned)(*s++ - '0'); return v; }
static void copy(char* dst, const char* src, usize size) { usize i = 0; while (src[i] && i + 1 < size) { dst[i] = src[i]; i++; } dst[i] = 0; }
static int starts(const char* s, const char* p) { while (*p) if (*s++ != *p++) return 0; return 1; }

/* Split a tab-separated line in place. */
static int fields(char* line, char** f, int max) {
    int n = 0; f[n++] = line;
    for (char* p = line; *p && n < max; p++) if (*p == '\t') { *p = 0; f[n++] = p + 1; }
    return n;
}

/* Streaming line reader over fs_read_area. */
static char chunk[2048];
static char line_buf[1024];
static usize chunk_len, chunk_pos, file_pos;
static const char* reading;
static void reader_open(const char* path) { reading = path; chunk_len = chunk_pos = file_pos = 0; }
static int next_line(void) {
    usize n = 0; int any = 0;
    for (;;) {
        if (chunk_pos == chunk_len) {
            usize got = 0;
            if (api->fs_read_area(reading, file_pos, chunk, sizeof(chunk), &got) != 0 || !got) break;
            file_pos += got; chunk_len = got; chunk_pos = 0;
        }
        char c = chunk[chunk_pos++]; any = 1;
        if (c == '\n') break;
        if (c != '\r' && n + 1 < sizeof(line_buf)) line_buf[n++] = c;
    }
    line_buf[n] = 0;
    return any;
}

enum { SEC_NONE, SEC_FILES, SEC_TYPES, SEC_SYMBOLS, SEC_FUNCTIONS, SEC_GLOBALS, SEC_LINES };

/* Pass 1: functions, variables, inline chains, symbols and line rows. */
static void pass_one(void) {
    int section = SEC_NONE;
    /* State while walking one FN body. */
    int in_fn[MAX_ADDRESSES] = {0};
    int depth[MAX_ADDRESSES] = {0}, scope_ok[MAX_ADDRESSES][34];
    char* f[8];
    while (next_line()) {
        char* l = line_buf;
        if (l[0] == '[') {
            section = starts(l, "[files]") ? SEC_FILES : starts(l, "[types]") ? SEC_TYPES :
                      starts(l, "[symbols]") ? SEC_SYMBOLS : starts(l, "[functions]") ? SEC_FUNCTIONS :
                      starts(l, "[globals]") ? SEC_GLOBALS : starts(l, "[lines]") ? SEC_LINES : SEC_NONE;
            continue;
        }
        if (section == SEC_NONE && starts(l, "relocatable\t")) relocatable = l[12] == '1';
        if (section == SEC_SYMBOLS && l[0] == 'S') {
            int n = fields(l, f, 6); usize value, size;
            if (n < 6 || parse_hex(f[1], &value) || parse_hex(f[2], &size)) continue;
            if (!starts(f[3], "FUNC") && !starts(f[3], "NOTYPE") && !starts(f[3], "OBJECT")) continue;
            for (int i = 0; i < lookup_count; i++) {
                struct Lookup* q = &lookups[i];
                if (value > q->address) continue;
                if (size && q->address - value >= size && starts(f[3], "OBJECT")) continue;
                if (!q->have_sym || value >= q->sym_value) {
                    q->have_sym = 1; q->sym_value = value; q->sym_size = size; copy(q->sym, f[5], TEXT);
                }
            }
        } else if (section == SEC_FUNCTIONS) {
            if (starts(l, "FN\t")) {
                int n = fields(l, f, 6); usize low, high;
                for (int i = 0; i < lookup_count; i++) in_fn[i] = 0;
                if (n < 6 || parse_hex(f[1], &low) || parse_hex(f[2], &high)) continue;
                for (int i = 0; i < lookup_count; i++) {
                    struct Lookup* q = &lookups[i];
                    if (q->address < low || q->address >= high) continue;
                    if (q->have_fn && high - low >= q->fn_high - q->fn_low) continue;
                    q->have_fn = 1; q->fn_low = low; q->fn_high = high;
                    copy(q->fn, f[5], TEXT); copy(q->fn_decl, f[3], sizeof(q->fn_decl));
                    q->var_count = 0; q->inl_count = 0;
                    in_fn[i] = 1; depth[i] = 0; scope_ok[i][0] = 1;
                }
                continue;
            }
            /* Copy before splitting: each lookup may keep the raw line. */
            char raw[TEXT]; copy(raw, l, TEXT);
            for (int i = 0; i < lookup_count; i++) {
                if (!in_fn[i]) continue;
                struct Lookup* q = &lookups[i];
                if (starts(raw, "B\t") || starts(raw, "IN\t")) {
                    char tmp[TEXT]; copy(tmp, raw, TEXT);
                    int n = fields(tmp, f, 5); usize low = 0, high = 0;
                    int inside = n >= 3 && !parse_hex(f[1], &low) && !parse_hex(f[2], &high) &&
                                 q->address >= low && q->address < high;
                    if (n >= 3 && f[1][0] == '-') inside = 1; /* unknown range: keep */
                    int ok = scope_ok[i][depth[i]] && inside;
                    if (depth[i] < 33) scope_ok[i][++depth[i]] = ok;
                    if (ok && raw[0] == 'I' && n >= 5 && q->inl_count < MAX_INLINE) {
                        char* t = q->inl[q->inl_count++]; copy(t, f[4], TEXT);
                        usize at = 0; while (t[at]) at++;
                        const char* call = " called at file#";
                        for (usize k = 0; call[k] && at + 1 < TEXT; k++) t[at++] = call[k];
                        for (usize k = 0; f[3][k] && at + 1 < TEXT; k++) t[at++] = f[3][k];
                        t[at] = 0;
                    }
                } else if (starts(raw, "BE")) {
                    if (depth[i] > 0) depth[i]--;
                } else if ((raw[0] == 'P' || raw[0] == 'V') && raw[1] == '\t') {
                    if (!scope_ok[i][depth[i]] || q->var_count >= MAX_VARS) continue;
                    q->vars[q->var_count].kind = raw[0];
                    copy(q->vars[q->var_count].text, raw + 2, TEXT);
                    q->var_count++;
                } else if (raw[0] == '\t' && raw[1] == 'R' && q->var_count) {
                    /* Location list entry: keep only the one covering the address. */
                    char tmp[TEXT]; copy(tmp, raw + 1, TEXT);
                    int n = fields(tmp, f, 4); usize low, high;
                    if (n == 4 && !parse_hex(f[1], &low) && !parse_hex(f[2], &high) &&
                        q->address >= low && q->address < high) {
                        struct Var* v = &q->vars[q->var_count - 1];
                        usize at = 0; while (v->text[at]) at++;
                        const char* here = "  @here: ";
                        for (usize k = 0; here[k] && at + 1 < TEXT; k++) v->text[at++] = here[k];
                        for (usize k = 0; f[3][k] && at + 1 < TEXT; k++) v->text[at++] = f[3][k];
                        v->text[at] = 0;
                    }
                }
            }
        } else if (section == SEC_LINES && l[0] == 'L') {
            int n = fields(l, f, 5); usize address;
            if (n < 5 || parse_hex(f[1], &address)) continue;
            for (int i = 0; i < lookup_count; i++) {
                struct Lookup* q = &lookups[i];
                if (address > q->address || (q->have_line && address < q->line_address)) continue;
                q->have_line = 1; q->line_address = address;
                q->line_file = parse_dec(f[2]); q->line = parse_dec(f[3]); q->column = parse_dec(f[4]);
            }
        }
    }
}

/* Pass 2: file names for the line rows and function declarations. */
static void pass_two(void) {
    int section = SEC_NONE; char* f[4];
    for (int i = 0; i < lookup_count; i++) {
        const char* d = lookups[i].fn_decl;
        lookups[i].fn_file_id = parse_dec(d);
    }
    while (next_line()) {
        if (line_buf[0] == '[') {
            if (section == SEC_FILES) break;  /* [files] comes first */
            section = starts(line_buf, "[files]") ? SEC_FILES : SEC_NONE;
            continue;
        }
        if (section != SEC_FILES || line_buf[0] != 'F') continue;
        if (fields(line_buf, f, 3) < 3) continue;
        unsigned id = parse_dec(f[1]);
        for (int i = 0; i < lookup_count; i++) {
            if (lookups[i].have_line && lookups[i].line_file == id) copy(lookups[i].file, f[2], TEXT);
            if (lookups[i].have_fn && lookups[i].fn_file_id == id) copy(lookups[i].fn_file, f[2], TEXT);
        }
    }
}

static void report(const struct Lookup* q) {
    out_hex(q->address); out(":\n");
    if (q->have_fn) {
        out("  function "); out(q->fn); out("+"); out_hex(q->address - q->fn_low);
        if (q->fn_file[0]) { out("  (defined "); out(q->fn_file); out(":"); { const char* c = q->fn_decl; while (*c && *c != ':') c++; out(*c ? c + 1 : "?"); } out(")"); }
        out("\n");
    }
    if (q->have_line) {
        out("  source   "); out(q->file[0] ? q->file : "?"); out(":"); out_dec(q->line);
        if (q->column) { out(":"); out_dec(q->column); }
        out("\n");
    }
    for (int i = q->inl_count - 1; i >= 0; i--) { out("  inlined  "); out(q->inl[i]); out("\n"); }
    if (q->have_sym) {
        out("  symbol   "); out(q->sym); out("+"); out_hex(q->address - q->sym_value); out("\n");
    }
    if (!q->have_fn && !q->have_line && !q->have_sym) out("  no symbol covers this address\n");
    for (int i = 0; i < q->var_count; i++) {
        /* type  location  decl  name [  @here: location] */
        char tmp[TEXT]; char* f[5]; copy(tmp, q->vars[i].text, TEXT);
        int n = fields(tmp, f, 5);
        out(q->vars[i].kind == 'P' ? "  param    " : "  local    ");
        out(n >= 4 ? f[3] : tmp);
        if (n >= 2) { out("  ["); out(f[1]); out("]"); }
        if (n >= 3) { out("  decl "); out(f[2]); }
        out("\n");
    }
    if (!q->have_line && q->have_sym)
        out("  (no line table: build with SYMBOLS=<path>:ON for lines and variables)\n");
}

void app_main(const struct KernelApi* kernel) {
    api = kernel;
    const char* args = api->get_command_line ? api->get_command_line() : "";
    char words[MAX_ADDRESSES + 1][TEXT]; int count = 0;
    while (*args && count <= MAX_ADDRESSES) {
        while (*args == ' ') args++;
        if (!*args) break;
        usize n = 0;
        while (*args && *args != ' ') { if (n + 1 < TEXT) words[count][n++] = *args; args++; }
        words[count++][n] = 0;
    }
    if (count < 2) {
        out("usage: SYMLOOK <file.SDSYM | program path> <hex address> [address ...]\n"
            "  addresses: offsets from a crash report (image offset on x86_64,\n"
            "  absolute address on i686). Example:\n"
            "  SYMLOOK /SDOS/PROGRAMS/HELLO.BIN 0x1a2f\n");
        return;
    }
    char path[TEXT + 32];
    usize len = 0; while (words[0][len]) len++;
    if (len > 6 && starts(words[0] + len - 6, ".SDSYM")) copy(path, words[0], sizeof(path));
    else {
        const char* sub = words[0][0] == '/' ? words[0] + 1 : words[0];
        if (starts(sub, "SDOS/")) sub += 5;
        copy(path, "/SDOS/SYMBOLS/", sizeof(path));
        usize at = 14; while (*sub && at + 7 < sizeof(path)) path[at++] = *sub++;
        copy(path + at, ".SDSYM", sizeof(path) - at);
    }
    if (!api->fs_read_area || !api->fs_is_file(path)) {
        out("SYMLOOK: no symbol file "); out(path);
        out("\n  build with: export SYMBOLS=\"<program path>:ON\"\n");
        return;
    }
    for (int i = 1; i < count && lookup_count < MAX_ADDRESSES; i++) {
        if (parse_hex(words[i], &lookups[lookup_count].address)) { out("SYMLOOK: bad address "); out(words[i]); out("\n"); continue; }
        lookup_count++;
    }
    reader_open(path); pass_one();
    reader_open(path); pass_two();
    out(path); out(relocatable ? " (relocatable: addresses are image offsets)\n" : " (fixed address image)\n");
    for (int i = 0; i < lookup_count; i++) report(&lookups[i]);
}
