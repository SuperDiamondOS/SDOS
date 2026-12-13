#ifndef SDOS_SDFS_HOST_H
#define SDOS_SDFS_HOST_H

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>
#include "encrypted_io.h"

/* Linux getrandom blocks until the OS CSPRNG is initialized; no PRNG fallback. */
static inline int sdfs_host_random(void *context, void *out, size_t length) {
    unsigned char *cursor = out;
    (void)context;
    while (length) {
        ssize_t count = getrandom(cursor, length > 256 ? 256 : length, 0);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return -1;
        cursor += count;
        length -= (size_t)count;
    }
    return 0;
}

/* Password bytes never enter argv or diagnostics. A file's final LF/CRLF is
   removed once, all other bytes are significant. Caller must wipe the buffer. */
static inline int sdfs_host_password(unsigned char out[SDFS_CRYPTO_PASSWORD_MAX + 3],
                                     size_t *length, int provisioning_default) {
    const char *value = getenv("SDFS_PASSWORD"), *path = getenv("SDFS_PASSWORD_FILE");
    struct stat before, after;
    size_t used = 0;
    int fd;
    *length = 0;
    if (value && path) return SDFS_INVALID;
    if (path) {
        if (!*path || lstat(path, &before) || !S_ISREG(before.st_mode)) return SDFS_INVALID;
        fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        if (fd < 0) return SDFS_IO;
        if (fstat(fd, &after) || !S_ISREG(after.st_mode) ||
            before.st_dev != after.st_dev || before.st_ino != after.st_ino) {
            close(fd); return SDFS_INVALID;
        }
        while (used < SDFS_CRYPTO_PASSWORD_MAX + 3) {
            ssize_t count = read(fd, out + used, SDFS_CRYPTO_PASSWORD_MAX + 3 - used);
            if (count < 0 && errno == EINTR) continue;
            if (count < 0) { close(fd); return SDFS_IO; }
            if (!count) break;
            used += (size_t)count;
        }
        close(fd);
        if (used && out[used - 1] == '\n') {
            --used;
            if (used && out[used - 1] == '\r') --used;
        }
    } else {
        if (!value) {
            if (!provisioning_default) return SDFS_LOCKED;
            value = "KRNL_DEFAULTPASS";
        }
        used = strlen(value);
        if (used <= SDFS_CRYPTO_PASSWORD_MAX) memcpy(out, value, used);
    }
    if (!used || used > SDFS_CRYPTO_PASSWORD_MAX) return SDFS_INVALID;
    *length = used;
    return SDFS_OK;
}

static inline int sdfs_host_check_identity(struct Sdfs *fs, struct SdfsEncrypted *encrypted) {
    struct SdfsInfo inner;
    struct SdfsEncryptedInfo outer;
    int result;
    if (!encrypted) return SDFS_OK;
    result = sdfs_info(fs, &inner);
    if (!result) result = sdfs_encrypted_get_info(encrypted, &outer);
    if (!result && (memcmp(inner.uuid, outer.uuid, sizeof(inner.uuid)) ||
                    strcmp(inner.label, outer.label))) result = SDFS_CORRUPT;
    return result;
}

/* Identity gate before either journal can write. This reads the authenticated
   logical superblock (including any committed envelope overlay), not a mount:
   mounting a writable filesystem could replay its journal before we compare.
   Full format/ownership validation remains the shared engine's responsibility. */
static inline int sdfs_host_check_io_identity(struct SdfsEncrypted *encrypted) {
    const struct SdfsIo *io;
    struct SdfsEncryptedInfo outer;
    unsigned char page[SDFS_BLOCK_SIZE];
    sdfs_u64 label_length;
    sdfs_size used;
    sdfs_u32 crc;
    int result;
    if (!encrypted) return SDFS_OK;
    io = sdfs_encrypted_io(encrypted);
    if (!io || !io->read) return SDFS_INVALID;
    result = sdfs_encrypted_get_info(encrypted, &outer);
    if (!result) result = io->read(io->context, 0, 8, page);
    if (result) return result;
    crc = (sdfs_u32)page[4092] | (sdfs_u32)page[4093] << 8 |
          (sdfs_u32)page[4094] << 16 | (sdfs_u32)page[4095] << 24;
    if (memcmp(page, SDFS_MAGIC, 8) || crc != sdfs_crc32(page, 4092) ||
        memcmp(page + 72, outer.uuid, sizeof(outer.uuid))) return SDFS_CORRUPT;
    result = sdfs_varint_get(page + 88, 4092 - 88, &label_length, &used);
    if (result || label_length > 255 || strlen(outer.label) != label_length ||
        memcmp(page + 88 + used, outer.label, (size_t)label_length)) return SDFS_CORRUPT;
    return SDFS_OK;
}

#endif
