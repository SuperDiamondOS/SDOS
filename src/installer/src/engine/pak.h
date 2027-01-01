/* Reads a PAK from beginning to end: every folder and file of one volume. The format is in
   src/installer/README.md; src/build/pak.py writes it. */
#ifndef SDOS_INSTALLER_PAK_H
#define SDOS_INSTALLER_PAK_H
#include "user_api.h"

#define PAK_PIECE 65536U                    /* the most in one piece of a file */
#define PAK_PATH 1004U
enum PakResult { PAK_OK = 0, PAK_END = 1, PAK_UNREADABLE = -1, PAK_DAMAGED = -2 };
enum PakKind { PAK_LAST = 0, PAK_FOLDER = 1, PAK_FILE = 2 };

struct Pak {
    const struct KernelApi* api;
    const char* file;
    usize at, size, have, used;             /* bytes[used, have) is what was read before "at" */
    unsigned long long bytes_total, left;   /* of all files; of the current one */
    u32 entries, folders, files;
    u8* bytes;                              /* two buffers of PAK_PIECE: the file, and the head of an entry */
};
struct PakEntry {
    char path[PAK_PATH];                    /* begins with / */
    u32 kind, attributes, properties;       /* attributes as on FAT */
    unsigned long long size;
    u8 created[8], modified[8], accessed[8];        /* as in SDFS; year 0: not known */
    const u8 *property, *property_end;
};
struct PakProperty { char name[256]; const u8* value; u32 size; };

int pak_open(struct Pak* p, const struct KernelApi* api, const char* file);
void pak_close(struct Pak* p);
int pak_next(struct Pak* p, struct PakEntry* e);                    /* PAK_END after the last */
int pak_property(struct PakEntry* e, struct PakProperty* out);      /* PAK_END after the last */
/* The next piece of the current file, at most PAK_PIECE bytes; PAK_END after the last. All pieces
   have to be read before the next entry. */
int pak_piece(struct Pak* p, u8* out, u32* size);
#endif
