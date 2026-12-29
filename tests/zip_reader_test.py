"""The .zip reader of SDOSAppBox against Python's zipfile, and with damaged files (host, sanitizers)."""
import io, os, random, subprocess, sys, zipfile
R = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); B = R + "/build/tests/zip"; os.makedirs(B, exist_ok=True)
open(B + "/t.c", "w").write(r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32;
#include "zip_reader.h"
static u8* data; static u32 size;
static int rd(void* u, u32 at, void* to, u32 n) { (void)u; if (at > size || n > size - at) return -1; memcpy(to, data + at, n); return 0; }
static u32 sum, total;
static int wr(void* u, const void* p, u32 n) { (void)u; if (n > ZIP_WINDOW) abort(); for (u32 i = 0; i < n; i++) sum = sum * 31 + ((const u8*)p)[i]; total += n; return 0; }
static void one(int show) {
    static struct Zip z; struct ZipEntry e; int rc;
    if (zip_open(&z, rd, 0, size)) { if (show) puts("no zip"); return; }
    while ((rc = zip_next(&z, &e)) > 0) {
        if (e.folder) { if (show) printf("D %s\n", e.name); continue; }
        sum = total = 0; int bad = e.size > 50000000 ? -1 : zip_extract(&z, &e, wr, 0);
        if (show) printf("F %s %u %u %d\n", e.name, total, sum, bad);
    }
    if (show) printf("end %d\n", rc);
}
int main(int c, char** v) {
    FILE* f = fopen(v[1], "rb"); fseek(f, 0, SEEK_END); size = (u32)ftell(f); rewind(f); u8* whole = malloc(size + 1); if (fread(whole, 1, size, f) != size) return 1; fclose(f);
    data = whole; one(1);
    if (c > 2) { u32 full = size; srand(1);
        for (int i = 0; i < atoi(v[2]); i++) { size = i % 7 ? full : (u32)rand() % (full + 1); data = malloc(size + 1); memcpy(data, whole, size); for (int k = rand() % 6; k >= 0 && size; k--) data[i % 3 ? size - 1 - (u32)rand() % (size < 400 ? size : 400) : (u32)rand() % size] = (u8)rand(); one(0); free(data); }
        puts("damaged ones done"); }
    free(whole); return 0; }
''')
subprocess.check_call(["gcc", "-O2", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-fno-sanitize-recover", "-I" + R + "/src/files/SDOS/SDOSAPPBOX/SERVICE.BIN", B + "/t.c", "-o", B + "/t"])
def run(name, raw, *more):
    open(B + "/" + name, "wb").write(raw); return subprocess.run([B + "/t", B + "/" + name, *more], stdout=subprocess.PIPE, check=True).stdout.decode().splitlines()
def check(ok, what):
    if not ok: sys.exit("FAIL " + what)
def total(b):
    s = 0
    for x in b: s = (s * 31 + x) & 0xffffffff
    return s
r = random.Random(5); files = {"APPBOX.INI": b"ID=x\n", "empty": b"", "a/b/text.txt": b"the quick brown fox " * 9000, "random.bin": bytes(r.randrange(256) for _ in range(200001)), "mixed": b"".join(bytes([r.randrange(4)]) * r.randrange(1, 300) for _ in range(3000)), "exact": bytes(range(256)) * 128}
for level in (0, 1, 6, 9):
    for comment in (b"", b"c" * 40000):
        m = io.BytesIO()
        with zipfile.ZipFile(m, "w", zipfile.ZIP_DEFLATED if level else zipfile.ZIP_STORED, compresslevel=level or None) as z:
            z.writestr("folder/", b"")
            for n, b in files.items(): z.writestr(n, b)
            z.comment = comment
        out = run("good.zip", m.getvalue()); want = ["D folder"] + ["F %s %d %d 0" % (n, len(b), total(b)) for n, b in files.items()] + ["end 0"]
        check(out == want, "level %d: %s" % (level, out))
for name in ("../x", "a/../x", "/x", "a//b", "a/./b", "c:x", "a/..", "x.", "nul\x01", "..\\x", "n" * 130):
    m = io.BytesIO(); i = zipfile.ZipInfo("Q"); z = zipfile.ZipFile(m, "w"); z.writestr("ok", b"1"); z.writestr("Q" * len(name), b"bad"); z.close()
    out = run("bad.zip", m.getvalue().replace(b"Q" * len(name), name.encode())); check(out[-1] == "end -1" and len(out) == 2, "name %r: %s" % (name, out))
m = io.BytesIO(); z = zipfile.ZipFile(m, "w", zipfile.ZIP_DEFLATED); z.writestr("a\\b.txt", b"1"); z.close(); check(run("w.zip", m.getvalue())[0].startswith("F a/b.txt 1 "), "backslash")
check(run("none.zip", b"")[-1] == "no zip" and run("none.zip", b"PK" * 50)[-1] == "no zip", "no zip")
m = io.BytesIO()
with zipfile.ZipFile(m, "w", zipfile.ZIP_DEFLATED) as z:
    for n in ("APPBOX.INI", "a/b/text.txt"): z.writestr(n, files[n][:3000])
    z.writestr("r", files["mixed"][:5000])
check(run("fuzz.zip", m.getvalue(), "20000")[-1] == "damaged ones done", "damaged")
print("PASS zip reader: stored, deflated, comments, names that leave the folder, 20000 damaged files")
