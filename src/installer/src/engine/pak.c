#include "pak.h"
#include "../../../kernel/core/sdfs/sdfs.h"

#define HEAD 60U
#define ENTRY 42U
#define ZEROS 0x80000000U

static u32 get16(const u8* p) { return (u32)p[0] | (u32)p[1] << 8; }
static u32 get32(const u8* p) { return get16(p) | get16(p + 2) << 16; }
static unsigned long long get64(const u8* p) { return get32(p) | (unsigned long long)get32(p + 4) << 32; }
static void copy(void* to, const void* from, u32 size) { for (u32 i = 0; i < size; i++) ((u8*)to)[i] = ((const u8*)from)[i]; }

static int take(struct Pak* p, u8* to, usize size) {
    while (size) {
        if (p->used == p->have) {
            usize want = p->size - p->at < PAK_PIECE ? p->size - p->at : PAK_PIECE, got = 0;
            if (!want) return PAK_DAMAGED;
            if (p->api->fs_read_area(p->file, p->at, p->bytes, want, &got) || got != want) return PAK_UNREADABLE;
            p->at += got; p->have = got; p->used = 0;
        }
        usize part = p->have - p->used < size ? p->have - p->used : size;
        copy(to, p->bytes + p->used, (u32)part);
        p->used += part; to += part; size -= part;
    }
    return PAK_OK;
}
static int checked(struct Pak* p, u8* to, u32 size) {
    u8 crc[4]; int rc = take(p, to, size);
    if (!rc) rc = take(p, crc, 4);
    return rc ? rc : get32(crc) == sdfs_crc32(to, size) ? PAK_OK : PAK_DAMAGED;
}

int pak_open(struct Pak* p, const struct KernelApi* api, const char* file) {
    u8 head[HEAD]; static const char magic[] = "SDOSPAK1";
    if (!p->bytes) p->bytes = api->mem_alloc(2U * PAK_PIECE);
    if (!p->bytes) return PAK_UNREADABLE;
    p->api = api; p->file = file; p->at = p->have = p->used = 0; p->left = 0;
    if (api->fs_get_file_size(file, &p->size)) return PAK_UNREADABLE;
    int rc = checked(p, head, HEAD); if (rc) return rc;
    for (u32 i = 0; i < 8U; i++) if (head[i] != (u8)magic[i]) return PAK_DAMAGED;
    if (get32(head + 8) != 1U) return PAK_DAMAGED;
    p->entries = get32(head + 12); p->folders = get32(head + 16); p->files = get32(head + 20);
    p->bytes_total = get64(head + 24);
    return PAK_OK;
}
void pak_close(struct Pak* p) { if (p->bytes) p->api->mem_free(p->bytes); p->bytes = 0; }

int pak_next(struct Pak* p, struct PakEntry* e) {
    u8 raw[4], *head = p->bytes + PAK_PIECE;
    if (p->left) return PAK_DAMAGED;
    int rc = take(p, raw, 4); if (rc) return rc;
    u32 size = get32(raw);
    if (!size || size > PAK_PIECE) return PAK_DAMAGED;
    rc = checked(p, head, size); if (rc) return rc;
    if (head[0] == PAK_LAST) return PAK_END;
    if (size < ENTRY || head[0] > PAK_FILE) return PAK_DAMAGED;
    u32 length = get16(head + 40);
    if (!length || length + 2U > sizeof(e->path) || length > size - ENTRY) return PAK_DAMAGED;
    e->kind = head[0]; e->properties = get16(head + 2); e->attributes = get32(head + 4);
    copy(e->created, head + 8, 8); copy(e->modified, head + 16, 8); copy(e->accessed, head + 24, 8);
    e->size = get64(head + 32);
    e->path[0] = '/'; copy(e->path + 1, head + ENTRY, length); e->path[length + 1U] = 0;
    e->property = head + ENTRY + length; e->property_end = head + size;
    p->left = e->kind == PAK_FILE ? e->size : 0;
    return PAK_OK;
}
int pak_property(struct PakEntry* e, struct PakProperty* out) {
    if (!e->properties) return PAK_END;
    u32 left = (u32)(e->property_end - e->property), name, size;
    if (left < 6U) return PAK_DAMAGED;
    name = get16(e->property); size = get32(e->property + 2); left -= 6U;
    if (!name || name >= sizeof(out->name) || name > left || size > left - name) return PAK_DAMAGED;
    copy(out->name, e->property + 6, name); out->name[name] = 0;
    out->value = e->property + 6 + name; out->size = size;
    e->property += 6U + name + size; e->properties--;
    return PAK_OK;
}
int pak_piece(struct Pak* p, u8* out, u32* size) {
    u8 raw[8];
    if (!p->left) return PAK_END;
    int rc = take(p, raw, 8); if (rc) return rc;
    u32 count = get32(raw) & ~ZEROS;
    if (!count || count > PAK_PIECE || count > p->left) return PAK_DAMAGED;
    if (get32(raw) & ZEROS) for (u32 i = 0; i < count; i++) out[i] = 0;
    else { rc = take(p, out, count); if (rc) return rc; }
    if (sdfs_crc32(out, count) != get32(raw + 4)) return PAK_DAMAGED;
    p->left -= count; *size = count;
    return PAK_OK;
}
