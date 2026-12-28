/* ENV: environment variables, and the scripts that set them when SDOS starts.

     ENV                  list the variables          ENV NAME     show one
     ENV RELOAD           run the scripts in /SDOS/env again (administrators)
     ENV TEST FILE        run one script and show the result, without keeping it
     ENV BOOT             what the kernel starts: like RELOAD, but quiet

   The files *.envscr in /SDOS/env run in the order of their names. One statement in a line:

     # comment
     NAME = value         also NAME ?= value: only if it has no value yet
     PATH += folder       adds to a list separated by ':' unless it is in it; PATH =+ folder: at the front
     unset NAME
     print text
     if CONDITION ... else ... end
         CONDITION: NAME | exists PATH | A == B | A != B, each also with "not" before it

   $NAME and ${NAME} are replaced, $$ is a dollar sign. 'text' stays as it is, "text" keeps spaces and #. */
#include "user_api.h"
#include "env_api.h"

#define FOLDER "/SDOS/env"
#define SCRIPT_MAX 65536U
#define TEXT_MAX ENV_VALUE_MAX
#define DEPTH_MAX 16
static const struct KernelApi* k;
static struct EnvRequest request;
static char *line_text, *value_text, *other_text;      /* TEXT_MAX each */
static const char* script; static u32 line_number; static int failures;

static void print(const char* s) { k->print(s); }
static usize length(const char* s) { usize n = 0; while (s[n]) n++; return n; }
static char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static int equal(const char* a, const char* b) { while (*a && low(*a) == low(*b)) { a++; b++; } return low(*a) == low(*b); }
static int exact(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static int less(const char* a, const char* b) { while (*a && low(*a) == low(*b)) { a++; b++; } return (u8)low(*a) < (u8)low(*b); }
static int blank(char c) { return c == ' ' || c == '\t'; }
static int in_name(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; }
static void copy(char* to, const char* from, usize max) { usize n = 0; while (from[n] && n + 1 < max) { to[n] = from[n]; n++; } to[n] = 0; }
static void number(u32 v) { char t[12]; int n = 0; do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v); while (n) k->put_char(t[--n]); }

static int ask(u32 operation, const char* name) { request.size = sizeof(request); copy(request.name, name, sizeof(request.name)); return k->env_control(operation, &request, sizeof(request)); }
/* The value of a variable, "" without one. It stays valid until the next request. */
static const char* get(const char* name) { if (ask(ENV_GET, name)) request.value[0] = 0; return request.value; }
static int set(const char* name, const char* value) { copy(request.value, value, sizeof(request.value)); return ask(ENV_SET, name); }

static void complain(const char* what) {
    failures++; print("ENV: "); print(script); print(" line "); number(line_number); print(": "); print(what); print("\n");
}
/* Reads one value from *at into out: up to a blank (one: a word of a condition) or to the end of the line
   without the blanks there. 0, or what is wrong. */
static const char* take(const char** at, char* out, int one) {
    const char* s = *at; usize n = 0, keep = 0; char quote = 0;
    while (blank(*s)) s++;
    const char* first = s;
    for (; *s; s++) {
        if (quote) { if (*s == quote) { quote = 0; keep = n; continue; } }
        else if (*s == '"' || *s == '\'') { quote = *s; continue; }
        else if (one && blank(*s)) break;
        else if (*s == '#' && (s == first || blank(s[-1]))) { while (*s) s++; break; }
        if (*s == '$' && quote != '\'') {
            char name[ENV_NAME_MAX]; usize i = 0; int curly = s[1] == '{';
            if (s[1] == '$') s++;
            else {
                const char* v = s + 1 + curly;
                while (in_name(*v)) { if (i + 1 < sizeof(name)) name[i++] = *v; v++; }
                name[i] = 0;
                if (!i || (curly && *v != '}')) return "a name must follow $ (write $$ for a dollar sign)";
                s = curly ? v : v - 1;
                for (v = get(name); *v; v++) { if (n + 1 >= TEXT_MAX) return "the value is too long"; out[n++] = *v; }
                keep = n; continue;
            }
        }
        if (n + 1 >= TEXT_MAX) return "the value is too long";
        out[n++] = *s; if (quote || !blank(*s)) keep = n;
    }
    out[keep] = 0; *at = s;
    return quote ? "the closing quote is missing" : 0;
}
static int has_entry(const char* list, const char* entry) {
    for (;;) {
        usize n = 0; while (list[n] && list[n] != ':' && low(list[n]) == low(entry[n])) n++;
        if (!entry[n] && (!list[n] || list[n] == ':')) return 1;
        while (*list && *list != ':') list++;
        if (!*list++) return 0;
    }
}
/* 1, 0, or -1 after a message. */
static int condition(const char* s) {
    int not = 0; const char *wrong, *back;
    for (;;) {
        back = s; if ((wrong = take(&s, value_text, 1))) { complain(wrong); return -1; }
        if (!equal(value_text, "not")) break;
        not = !not;
    }
    while (blank(*s)) s++;
    if (!value_text[0] && !*s) { complain("a condition is missing"); return -1; }
    int yes;
    if (*s && equal(value_text, "exists")) {
        if ((wrong = take(&s, value_text, 1))) { complain(wrong); return -1; }
        yes = k->fs_is_file(value_text) || k->fs_is_dir(value_text);
    } else if ((s[0] == '=' || s[0] == '!') && s[1] == '=') {
        int differ = s[0] == '!'; s += 2;
        if ((wrong = take(&s, other_text, 1))) { complain(wrong); return -1; }
        yes = exact(value_text, other_text) != differ;
    } else {
        while (blank(*back)) back++;
        yes = back[0] == '$' || back[0] == '"' ? value_text[0] != 0 : get(value_text)[0] != 0;
    }
    while (blank(*s)) s++;
    if (*s && *s != '#') { complain("I expect the end of the line behind the condition"); return -1; }
    return yes != not;
}
static void assign(const char* name, char kind, const char* s) {
    const char* wrong = take(&s, value_text, 0);
    if (wrong) { complain(wrong); return; }
    if (kind == '?' && get(name)[0]) return;
    if (kind == '+' || kind == '-') {
        const char* old = get(name); usize a = length(old), b = length(value_text);
        if (!b || (a && has_entry(old, value_text))) return;
        if (a) {
            if (a + b + 2 > TEXT_MAX) { complain("the value is too long"); return; }
            if (kind == '+') { copy(other_text, old, TEXT_MAX); other_text[a] = ':'; copy(other_text + a + 1, value_text, TEXT_MAX - a - 1); }
            else { copy(other_text, value_text, TEXT_MAX); other_text[b] = ':'; copy(other_text + b + 1, old, TEXT_MAX - b - 1); }
            copy(value_text, other_text, TEXT_MAX);
        }
    }
    int rc = set(name, value_text);
    if (rc) complain(rc == ENV_FULL ? "no room for more variables" : "this is not a name: letters, digits and _ only, no digit first");
}
/* state[]: 1 the lines are for us, 0 not, but its else would be, -1 not at all */
static void run(char* text) {
    int state[DEPTH_MAX + 1], depth = 0, other[DEPTH_MAX + 1]; state[0] = 1; other[0] = 1; line_number = 0;
    while (*text) {
        usize n = 0; int cut = 0; line_number++;
        while (*text && *text != '\n') { if (n + 1 < TEXT_MAX) line_text[n++] = *text; else cut = 1; text++; }
        if (*text) text++;
        while (n && (line_text[n - 1] == '\r' || blank(line_text[n - 1]))) n--;
        line_text[n] = 0; const char* s = line_text; while (blank(*s)) s++;
        if (cut) { complain("the line is too long"); continue; }
        if (!*s || *s == '#') continue;
        char word[ENV_NAME_MAX]; usize w = 0; const char* rest = s;
        while (in_name(*rest)) { if (w + 1 < sizeof(word)) word[w++] = *rest; rest++; }
        word[w] = 0; while (blank(*rest)) rest++;
        char kind = 0;
        if (rest[0] == '=' && rest[1] == '+') { kind = '-'; rest += 2; } else if (rest[0] == '=') { kind = '='; rest++; }
        else if ((rest[0] == '+' || rest[0] == '?') && rest[1] == '=') { kind = rest[0]; rest += 2; }
        int on = state[depth] == 1;
        if (w && kind) { if (on) assign(word, kind, rest); }
        else if (equal(word, "if")) {
            if (depth == DEPTH_MAX) { complain("too many if inside each other"); return; }
            int yes = on ? condition(rest) : -1; state[++depth] = yes; other[depth] = 0;
        } else if (equal(word, "else") && (!*rest || *rest == '#')) {
            if (!depth || other[depth]) complain("else without if");
            else { other[depth] = 1; state[depth] = state[depth] == 0 ? 1 : -1; }
        } else if (equal(word, "end") && (!*rest || *rest == '#')) { if (depth) depth--; else complain("end without if"); }
        else if (equal(word, "unset")) {
            if (!on) continue;
            const char* wrong = take(&rest, value_text, 1); if (wrong) complain(wrong); else if (ask(ENV_UNSET, value_text) < 0) complain("this is not a name");
        } else if (equal(word, "print")) {
            if (!on) continue;
            const char* wrong = take(&rest, value_text, 0); if (wrong) complain(wrong); else { print(value_text); print("\n"); }
        } else if (on) complain("I expect NAME = value, NAME += value, if, else, end, unset or print");
    }
    if (depth) complain("end is missing");
}
static int run_file(const char* path) {
    usize size = 0, got = 0; script = path; line_number = 0;
    if (k->fs_get_file_size(path, &size) || size > SCRIPT_MAX) { complain(size > SCRIPT_MAX ? "scripts can have 64 KiB" : "cannot read it"); return -1; }
    char* text = k->mem_alloc(size + 1); if (!text) { complain("not enough memory"); return -1; }
    int rc = size ? k->fs_read_file(path, text, size, &got) : 0;
    if (rc) complain("cannot read it"); else { text[got] = 0; run(text); }
    k->mem_free(text); return rc ? -1 : 0;
}
static int is_script(const char* name) { usize n = length(name); return n > 7 && equal(name + n - 7, ".envscr"); }
/* In the order of their names, without a list of them: each time the next one is looked for. */
static u32 run_folder(void) {
    static struct FsDirEntry e; static char last[sizeof(e.name)], next[sizeof(e.name)], path[sizeof(e.name) + 16]; u32 count = 0;
    for (;;) {
        next[0] = 0;
        for (usize i = 0; k->fs_list_dir(FOLDER, i, &e); i++)
            if (!e.is_directory && is_script(e.name) && (!count || less(last, e.name)) && (!next[0] || less(e.name, next))) copy(next, e.name, sizeof(next));
        if (!next[0]) return count;
        copy(path, FOLDER "/", sizeof(path)); copy(path + sizeof(FOLDER), next, sizeof(path) - sizeof(FOLDER));
        (void)run_file(path); copy(last, next, sizeof(last)); count++;
    }
}
static void start(void) {
    request.size = sizeof(request); (void)k->env_control(ENV_CLEAR, &request, sizeof(request));
    (void)set("SDOS_ARCH",
#ifdef SDOS_X86_64
        "x86_64"
#else
        "i686"
#endif
    );
}
static void list(void) {
    request.size = sizeof(request);
    for (request.index = 0; !k->env_control(ENV_LIST, &request, sizeof(request)); request.index++) { print(request.name); print("="); print(request.value); print("\n"); }
}
void app_main(const struct KernelApi* api) {
    k = api; const char* s = k->get_command_line ? k->get_command_line() : ""; char word[ENV_NAME_MAX]; usize n = 0;
    if (!k->env_control) { print("ENV: not available in this SDOS kernel.\n"); return; }
    char* room = k->mem_alloc(3 * TEXT_MAX); if (!room) { print("ENV: not enough memory.\n"); return; }
    line_text = room; value_text = room + TEXT_MAX; other_text = value_text + TEXT_MAX;
    while (blank(*s)) s++;
    while (*s && !blank(*s)) { if (n + 1 < sizeof(word)) word[n++] = *s; s++; }
    word[n] = 0; while (blank(*s)) s++;
    int boot = exact(word, "BOOT");
    if (!n) list();
    else if (boot || equal(word, "RELOAD")) {
        start(); u32 count = run_folder(); request.size = sizeof(request); int rc = k->env_control(ENV_PUBLISH, &request, sizeof(request));
        if (rc) print(rc == ENV_PERMISSION ? "ENV: administrators only.\n" : "ENV: it failed.\n");
        else if (!boot) { print("ENV: "); number(count); print(count == 1 ? " script" : " scripts"); print(failures ? " run, with mistakes. " : " run. "); print("Programs started from now on get the new values.\n"); }
    } else if (equal(word, "TEST") && *s) {
        usize e = length(s); while (e && blank(s[e - 1])) e--;
        char path[256]; copy(path, s, e + 1 < sizeof(path) ? e + 1 : sizeof(path));
        (void)k->env_control(ENV_RESET, (request.size = sizeof(request), &request), sizeof(request)); if (!run_file(path)) list();
    } else if (!*s && ask(ENV_GET, word) == 0) { print(request.value); print("\n"); }
    else if (!*s && ask(ENV_GET, word) == ENV_NONE) { print("ENV: there is no variable "); print(word); print(".\n"); }
    else print("Usage: ENV              list the variables\n       ENV NAME         show one\n       ENV RELOAD       run the scripts in " FOLDER " again\n"
               "       ENV TEST FILE    run one script and show the result, without keeping it\nIn the terminal, SET NAME=VALUE changes one until the terminal is closed.\n");
    k->mem_free(room);
}
