#include "encrypted_io.h"
#include "encrypted_io_v2.h"
#include <string.h>

#define LEGACY_VERSION 1U
#define LEGACY_HEADER_SECTORS 16U
#define LEGACY_RECORD_SECTORS 18U
#define HEADER_BYTES 4096U
#define HEADER_TAG 4080U
#define WRAP_SALT 320U
#define WRAP_NONCE 352U
#define WRAP_DATA 364U
#define WRAP_TAG 396U
#define HEADER_RESERVED 412U
#define META_BYTES 512U
#define RECORD_BYTES 4608U
#define RECORD_TAG 72U
#define MAX64 (~(sdfs_u64)0)

struct SdfsEncrypted {
    struct SdfsIo physical, logical;
    struct SdfsEncryptedV2 *compact;
    struct SdfsEncryptedHooks hooks;
    struct SdfsEncryptedInfo info;
    unsigned char dak[32];
    unsigned char headers[2][HEADER_BYTES];
    unsigned char record[2][RECORD_BYTES];
    sdfs_u64 record_generation;
    unsigned active_slot, record_slot, busy, poisoned, flush_enabled;
};

static const unsigned char zero_nonce[12] = {0};
static const unsigned char record_magic[8] = {'S','D','F','S','R','1','\r','\n'};

static sdfs_u32 get32(const unsigned char *p) {
    return (sdfs_u32)p[0] | (sdfs_u32)p[1] << 8 |
           (sdfs_u32)p[2] << 16 | (sdfs_u32)p[3] << 24;
}
static sdfs_u64 get64(const unsigned char *p) {
    return (sdfs_u64)get32(p) | (sdfs_u64)get32(p + 4) << 32;
}
static void put32(unsigned char *p, sdfs_u32 n) {
    unsigned i;
    for (i = 0; i < 4; ++i) p[i] = (unsigned char)(n >> (8 * i));
}
static void put64(unsigned char *p, sdfs_u64 n) {
    put32(p, (sdfs_u32)n); put32(p + 4, (sdfs_u32)(n >> 32));
}
static int all_zero(const unsigned char *p, sdfs_size n) {
    unsigned char bits = 0;
    while (n--) bits |= *p++;
    return !bits;
}
static sdfs_u64 divide_by_nine(sdfs_u64 n) {
    sdfs_u64 quotient = 0;
    unsigned remainder = 0, bit;
    /* Avoid a compiler-provided 64-bit division runtime on 32-bit kernels. */
    for (bit = 64; bit--;) {
        remainder = (remainder << 1) | (unsigned)((n >> bit) & 1);
        if (remainder >= 9) {
            remainder -= 9;
            quotient |= (sdfs_u64)1 << bit;
        }
    }
    return quotient;
}
static sdfs_u64 capacity(const struct SdfsIo *io) {
    if (io->sector_count < LEGACY_HEADER_SECTORS) return 0;
    return divide_by_nine((io->sector_count - LEGACY_HEADER_SECTORS) / 2) * 8;
}
static int physical_valid(const struct SdfsIo *io) {
    return io && io->read && io->alloc && io->free && capacity(io);
}
static int password_valid(const void *p, sdfs_size n) {
    return p && n && n <= SDFS_CRYPTO_PASSWORD_MAX;
}
static int rounds_valid(sdfs_u32 n) {
    return n >= SDFS_CRYPTO_KDF_MIN_ROUNDS && n <= SDFS_CRYPTO_KDF_MAX_ROUNDS;
}
static int crypto_result(int rc) {
    if (rc == SDFS_CRYPTO_AUTH) return SDFS_AUTH;
    if (rc == SDFS_CRYPTO_ENTROPY) return SDFS_ENTROPY;
    if (rc == SDFS_CRYPTO_CANCELLED) return SDFS_CANCELLED;
    return rc ? SDFS_INVALID : SDFS_OK;
}
#ifdef SDFS_ENCRYPTED_LEGACY_TEST
static int progress(struct SdfsEncrypted *v) {
    return v->hooks.progress && v->hooks.progress(v->hooks.progress_context)
           ? SDFS_CANCELLED : SDFS_OK;
}
#endif
static int random_bytes(struct SdfsEncrypted *v, void *out, sdfs_size n) {
    return crypto_result(sdfs_crypto_random(v->hooks.random,
                          v->hooks.random_context, out, n));
}
static int read_headers(struct SdfsEncrypted *v) {
    unsigned i;
    for (i = 0; i < 2; ++i)
        if (v->physical.read(v->physical.context, i * 8, 8, v->headers[i]))
            return SDFS_IO;
    return SDFS_OK;
}
static int envelope_version(const struct SdfsEncrypted *v) {
    int version = 0;
    unsigned slot;
    for (slot = 0; slot < 2; ++slot) {
        const unsigned char *h = v->headers[slot];
        sdfs_u32 candidate;
        if (memcmp(h, SDFS_ENCRYPTED_MAGIC, 8)) continue;
        candidate = get32(h + 8);
        if (candidate != LEGACY_VERSION && candidate != 2U)
            return SDFS_UNSUPPORTED;
        /* A recognized v2 slot forbids fallback to an old v1 keyslot. */
        if ((int)candidate > version) version = (int)candidate;
    }
    return version;
}
static int header_valid(const unsigned char *h, const struct SdfsIo *io) {
    sdfs_u32 label_length = get32(h + 56);
    if (memcmp(h, SDFS_ENCRYPTED_MAGIC, 8) ||
        get32(h + 8) != LEGACY_VERSION ||
        get32(h + 12) != HEADER_BYTES || get32(h + 16) != LEGACY_RECORD_SECTORS ||
        get32(h + 20) != 4096 || get64(h + 24) != capacity(io) ||
        !get64(h + 32) || all_zero(h + 40, 16) || label_length > 255 ||
        !rounds_valid(get32(h + 60))) return 0;
    /* Canonical padding prevents unauthenticated alternate interpretations. */
    if (!all_zero(h + 64 + label_length, 256 - label_length) ||
        !all_zero(h + HEADER_RESERVED, HEADER_TAG - HEADER_RESERVED)) return 0;
    for (sdfs_u32 i = 0; i < label_length; ++i) if (!h[64 + i]) return 0;
    return 1;
}
static void header_info(struct SdfsEncrypted *v, const unsigned char *h,
                        int unverified) {
    memset(&v->info, 0, sizeof(v->info));
    v->info.version = get32(h + 8);
    v->info.generation = get64(h + 32);
    v->info.logical_sector_count = get64(h + 24);
    memcpy(v->info.uuid, h + 40, 16);
    memcpy(v->info.label, h + 64, 256);
    if (unverified) v->info.flags |= SDFS_ENCRYPTED_INFO_UNVERIFIED;
    if (!v->flush_enabled) v->info.flags |= SDFS_ENCRYPTED_INFO_NO_FLUSH;
    if (v->physical.flags & SDFS_IO_READ_ONLY || !v->physical.write)
        v->info.flags |= SDFS_ENCRYPTED_INFO_READ_ONLY;
}
static void decode_wrapped(const unsigned char *h, struct SdfsCryptoWrappedKey *w) {
    memset(w, 0, sizeof(*w));
    w->rounds = get32(h + 60);
    memcpy(w->salt, h + WRAP_SALT, 32);
    memcpy(w->nonce, h + WRAP_NONCE, 12);
    memcpy(w->ciphertext, h + WRAP_DATA, 32);
    memcpy(w->tag, h + WRAP_TAG, 16);
}
static int header_key(struct SdfsEncrypted *v, const unsigned char *h,
                       unsigned char key[32]) {
    unsigned char info[40] = "SDFS-HDR-V1";
    memcpy(info + 16, h + 40, 16);
    memcpy(info + 32, h + 32, 8);
    return crypto_result(sdfs_crypto_hkdf_sha256(v->dak, 32, h + WRAP_SALT,
                        32, info, sizeof(info), key, 32));
}
static int header_auth(struct SdfsEncrypted *v, unsigned char *h, int seal) {
    unsigned char key[32];
    int rc = header_key(v, h, key);
    if (!rc) {
        if (seal) rc = crypto_result(sdfs_crypto_seal(key, zero_nonce, h,
                                HEADER_TAG, 0, 0, h + HEADER_TAG));
        else rc = crypto_result(sdfs_crypto_open(key, zero_nonce, h,
                                HEADER_TAG, 0, 0, h + HEADER_TAG));
    }
    sdfs_crypto_wipe(key, sizeof(key));
    return rc;
}
static int make_header(struct SdfsEncrypted *v, const void *password,
                        sdfs_size password_length, sdfs_u32 rounds,
                        sdfs_u64 generation) {
    struct SdfsCryptoWrappedKey w;
    unsigned char *h = v->headers[0];
    sdfs_u32 n = 0;
    int rc;
    while (n < 255 && v->info.label[n]) ++n;
    memset(h, 0, HEADER_BYTES);
    memcpy(h, SDFS_ENCRYPTED_MAGIC, 8);
    put32(h + 8, LEGACY_VERSION); put32(h + 12, HEADER_BYTES);
    put32(h + 16, LEGACY_RECORD_SECTORS); put32(h + 20, 4096);
    put64(h + 24, v->info.logical_sector_count); put64(h + 32, generation);
    memcpy(h + 40, v->info.uuid, 16); put32(h + 56, n); put32(h + 60, rounds);
    memcpy(h + 64, v->info.label, n);
    rc = crypto_result(sdfs_crypto_wrap_dak(v->dak, password, password_length,
            rounds, h, WRAP_SALT, v->hooks.random, v->hooks.random_context,
            v->hooks.progress, v->hooks.progress_context, &w));
    if (!rc) {
        memcpy(h + WRAP_SALT, w.salt, 32); memcpy(h + WRAP_NONCE, w.nonce, 12);
        memcpy(h + WRAP_DATA, w.ciphertext, 32); memcpy(h + WRAP_TAG, w.tag, 16);
        rc = header_auth(v, h, 1);
    }
    sdfs_crypto_wipe(&w, sizeof(w));
    return rc;
}
static int record_key(struct SdfsEncrypted *v, sdfs_u64 block, unsigned char *r,
                       unsigned char key[32]) {
    unsigned char info[40] = "SDFS-REC-V1";
    memcpy(info + 16, v->info.uuid, 16); put64(info + 32, block);
    return crypto_result(sdfs_crypto_hkdf_sha256(v->dak, 32, r + 40,
                        32, info, sizeof(info), key, 32));
}
static int authenticate_record(struct SdfsEncrypted *v, sdfs_u64 block,
                                unsigned char *r) {
    unsigned char key[32], tag[16];
    int rc;
    if (memcmp(r, record_magic, 8) || get32(r + 8) != 1 ||
        get32(r + 12) != META_BYTES || get64(r + 16) != block ||
        memcmp(r + 24, v->info.uuid, 16) || !get64(r + 88) ||
        !all_zero(r + 96, META_BYTES - 96))
        return SDFS_AUTH;
    memcpy(tag, r + RECORD_TAG, 16); memset(r + RECORD_TAG, 0, 16);
    rc = record_key(v, block, r, key);
    if (!rc) rc = crypto_result(sdfs_crypto_open(key, zero_nonce, r, META_BYTES,
                                     r + META_BYTES, 4096, tag));
    sdfs_crypto_wipe(key, sizeof(key)); sdfs_crypto_wipe(tag, sizeof(tag));
    return rc;
}
static int read_record(struct SdfsEncrypted *v, sdfs_u64 block) {
    int valid[2];
    unsigned slot, best;
    for (slot = 0; slot < 2; ++slot) {
        if (v->physical.read(v->physical.context,
                LEGACY_HEADER_SECTORS + block * LEGACY_RECORD_SECTORS + slot * 9, 9,
                v->record[slot])) return SDFS_IO;
        valid[slot] = authenticate_record(v, block, v->record[slot]) == SDFS_OK;
    }
    if (!valid[0] && !valid[1]) return SDFS_AUTH;
    best = valid[1] && (!valid[0] || get64(v->record[1] + 88) > get64(v->record[0] + 88));
    if (valid[0] && valid[1] && get64(v->record[0] + 88) == get64(v->record[1] + 88) &&
        memcmp(v->record[0], v->record[1], RECORD_BYTES)) return SDFS_AUTH;
    v->record_slot = best; v->record_generation = get64(v->record[best] + 88);
    return SDFS_OK;
}
static int seal_record(struct SdfsEncrypted *v, sdfs_u64 block,
                        unsigned char *r, sdfs_u64 generation) {
    unsigned char key[32], tag[16];
    int rc;
    memset(r, 0, META_BYTES); memcpy(r, record_magic, 8);
    put32(r + 8, 1); put32(r + 12, META_BYTES); put64(r + 16, block);
    memcpy(r + 24, v->info.uuid, 16);
    put64(r + 88, generation);
    rc = random_bytes(v, r + 40, 32);
    if (!rc) rc = record_key(v, block, r, key);
    if (!rc) rc = crypto_result(sdfs_crypto_seal(key, zero_nonce, r, META_BYTES,
                                     r + META_BYTES, 4096, tag));
    if (!rc) memcpy(r + RECORD_TAG, tag, 16);
    sdfs_crypto_wipe(key, sizeof(key)); sdfs_crypto_wipe(tag, sizeof(tag));
    return rc;
}
static int write_record(struct SdfsEncrypted *v, sdfs_u64 block) {
    unsigned slot = v->record_slot ^ 1U;
    int rc;
    if (v->record_generation == MAX64) return SDFS_RANGE;
    rc = seal_record(v, block, v->record[slot], v->record_generation + 1);
    if (!rc && v->physical.write(v->physical.context,
            LEGACY_HEADER_SECTORS + block * LEGACY_RECORD_SECTORS + slot * 9, 9, v->record[slot])) {
        v->poisoned = 1; rc = SDFS_IO;
    }
    return rc;
}
static int enter(struct SdfsEncrypted *v) {
    if (!v) return SDFS_INVALID;
    if (v->busy) return SDFS_BUSY;
    if (v->poisoned) return SDFS_LOCKED;
    v->busy = 1;
    return SDFS_OK;
}
static int transfer(struct SdfsEncrypted *v, sdfs_u64 sector, sdfs_u32 count,
                     void *buffer, int write) {
    unsigned char *p = buffer;
    sdfs_size bytes;
    int rc = enter(v);
    if (rc) return rc;
    if (sector > v->logical.sector_count || count > v->logical.sector_count - sector ||
        (sdfs_u64)count * 512 > (sdfs_size)-1 || (count && !buffer)) {
        v->busy = 0; return SDFS_RANGE;
    }
    bytes = (sdfs_size)count * 512;
    if (write && (v->logical.flags & SDFS_IO_READ_ONLY)) rc = SDFS_READ_ONLY;
    if (!rc && write && count && !v->hooks.random) rc = SDFS_ENTROPY;
    while (!rc && count) {
        sdfs_u64 block = sector / 8;
        unsigned offset = (unsigned)(sector % 8), n = 8 - offset;
        if (n > count) n = count;
        rc = read_record(v, block);
        if (rc) break;
        if (write) {
            unsigned slot = v->record_slot ^ 1U;
            memcpy(v->record[slot] + META_BYTES, v->record[v->record_slot] + META_BYTES, 4096);
            memcpy(v->record[slot] + META_BYTES + offset * 512, p, n * 512);
            rc = write_record(v, block);
        } else memcpy(p, v->record[v->record_slot] + META_BYTES + offset * 512, n * 512);
        p += n * 512; sector += n; count -= n;
    }
    if (rc && !write && bytes) sdfs_crypto_wipe(buffer, bytes);
    sdfs_crypto_wipe(v->record, sizeof(v->record));
    v->busy = 0;
    return rc;
}
static int logical_read(void *context, sdfs_u64 sector, sdfs_u32 count, void *out) {
    return transfer(context, sector, count, out, 0);
}
static int logical_write(void *context, sdfs_u64 sector, sdfs_u32 count, const void *in) {
    return transfer(context, sector, count, (void *)in, 1);
}
static int logical_flush(void *context) {
    struct SdfsEncrypted *v = context;
    int rc = enter(v);
    if (rc) return rc;
    if (!v->flush_enabled) rc = SDFS_UNSUPPORTED;
    else if (v->physical.flush(v->physical.context)) {
        v->poisoned = 1;
        rc = SDFS_IO;
    }
    v->busy = 0;
    return rc;
}
static void *logical_alloc(void *context, sdfs_size n) {
    struct SdfsEncrypted *v = context;
    return v->physical.alloc(v->physical.context, n);
}
static void logical_free(void *context, void *p) {
    struct SdfsEncrypted *v = context;
    v->physical.free(v->physical.context, p);
}
static struct SdfsEncrypted *new_volume(const struct SdfsIo *physical,
                                       const struct SdfsEncryptedHooks *hooks) {
    struct SdfsEncrypted *v = physical->alloc(physical->context, sizeof(*v));
    if (!v) return 0;
    memset(v, 0, sizeof(*v)); v->physical = *physical;
    if (hooks) v->hooks = *hooks;
    v->flush_enabled = physical->flush != 0;
    v->logical.context = v; v->logical.sector_count = capacity(physical);
    v->logical.flags = physical->flags;
    if (!physical->write) v->logical.flags |= SDFS_IO_READ_ONLY;
    v->logical.read = logical_read; v->logical.write = logical_write;
    v->logical.flush = v->flush_enabled ? logical_flush : 0;
    v->logical.alloc = logical_alloc; v->logical.free = logical_free;
    return v;
}
void sdfs_encrypted_close(struct SdfsEncrypted *v) {
    struct SdfsIo physical;
    if (!v || v->busy) return;
    if (v->compact) {
        struct SdfsEncryptedInfo info;
        /* The compact I/O callbacks also reject close during reentry. */
        if (sdfs_v2_info(v->compact, &info) == SDFS_BUSY) return;
        sdfs_v2_close(v->compact);
    }
    physical = v->physical;
    sdfs_crypto_wipe(v, sizeof(*v)); physical.free(physical.context, v);
}
const struct SdfsIo *sdfs_encrypted_io(struct SdfsEncrypted *v) {
    if (v && v->compact) return sdfs_v2_io(v->compact);
    return v ? &v->logical : 0;
}
int sdfs_encrypted_get_info(struct SdfsEncrypted *v, struct SdfsEncryptedInfo *out) {
    int rc;
    if (v && v->compact) return sdfs_v2_info(v->compact, out);
    if (!out) return SDFS_INVALID;
    memset(out, 0, sizeof(*out));
    rc = enter(v);
    if (rc) return rc;
    *out = v->info; v->busy = 0;
    return SDFS_OK;
}
int sdfs_encrypted_set_flush(struct SdfsEncrypted *v, int enabled) {
    if (v && v->compact) return sdfs_v2_flush_mode(v->compact, enabled);
    int rc = enter(v);
    if (rc) return rc;
    if (enabled && !v->physical.flush) rc = SDFS_UNSUPPORTED;
    else {
        v->flush_enabled = enabled != 0;
        v->logical.flush = enabled ? logical_flush : 0;
        if (enabled) v->info.flags &= ~SDFS_ENCRYPTED_INFO_NO_FLUSH;
        else v->info.flags |= SDFS_ENCRYPTED_INFO_NO_FLUSH;
    }
    v->busy = 0;
    return rc;
}
int sdfs_encrypted_probe(const struct SdfsIo *physical, struct SdfsEncryptedInfo *out) {
    struct SdfsEncrypted *v;
    int rc, version, valid[2];
    unsigned slot;
    if (!out) return SDFS_INVALID;
    memset(out, 0, sizeof(*out));
    if (!physical_valid(physical)) return SDFS_INVALID;
    v = new_volume(physical, 0);
    if (!v) return SDFS_NO_MEMORY;
    rc = read_headers(v);
    if (!rc) {
        version = envelope_version(v);
        if (version < 0 || version == 2) {
            rc = version < 0 ? version : sdfs_v2_probe(physical, out);
            sdfs_encrypted_close(v);
            return rc;
        }
        valid[0] = header_valid(v->headers[0], physical);
        valid[1] = header_valid(v->headers[1], physical);
        if (!valid[0] && !valid[1]) {
            rc = !memcmp(v->headers[0], SDFS_ENCRYPTED_MAGIC, 8) ||
                 !memcmp(v->headers[1], SDFS_ENCRYPTED_MAGIC, 8) ? SDFS_AUTH : SDFS_NOT_FOUND;
        } else {
            slot = valid[1] && (!valid[0] || get64(v->headers[1] + 32) >
                                            get64(v->headers[0] + 32));
            header_info(v, v->headers[slot], 1); *out = v->info;
        }
    }
    sdfs_encrypted_close(v);
    return rc;
}
int sdfs_encrypted_open(const struct SdfsIo *physical, const void *password,
                        sdfs_size password_length, const struct SdfsEncryptedHooks *hooks,
                        struct SdfsEncrypted **out) {
    struct SdfsEncrypted *v;
    struct SdfsCryptoWrappedKey w;
    int rc, version, valid[2], unlocked = -1;
    unsigned first, at, best;
    if (!out) return SDFS_INVALID;
    *out = 0;
    if (!physical_valid(physical) || !password_valid(password, password_length))
        return SDFS_INVALID;
    v = new_volume(physical, hooks);
    if (!v) return SDFS_NO_MEMORY;
    rc = read_headers(v);
    if (rc) goto done;
    version = envelope_version(v);
    if (version < 0) { rc = version; goto done; }
    if (version == 2) {
        rc = sdfs_v2_open(physical, password, password_length, hooks, &v->compact);
        if (rc) goto done;
        sdfs_crypto_wipe(v->headers, sizeof(v->headers));
        *out = v;
        return SDFS_OK;
    }
    valid[0] = header_valid(v->headers[0], physical);
    valid[1] = header_valid(v->headers[1], physical);
    if (!valid[0] && !valid[1]) { rc = SDFS_AUTH; goto done; }
    first = valid[1] && (!valid[0] || get64(v->headers[1] + 32) >
                                      get64(v->headers[0] + 32));
    rc = SDFS_LOCKED;
    for (at = 0; at < 2; ++at) {
        unsigned slot = first ^ at;
        if (!valid[slot]) continue;
        decode_wrapped(v->headers[slot], &w);
        rc = crypto_result(sdfs_crypto_unwrap_dak(&w, password, password_length,
                     v->headers[slot], WRAP_SALT, v->hooks.progress,
                     v->hooks.progress_context, v->dak));
        sdfs_crypto_wipe(&w, sizeof(w));
        if (rc == SDFS_CANCELLED) goto done;
        if (!rc && !header_auth(v, v->headers[slot], 0)) {
            unlocked = (int)slot; break;
        }
        rc = SDFS_LOCKED;
    }
    if (unlocked < 0) goto done;
    best = (unsigned)unlocked;
    for (at = 0; at < 2; ++at) {
        if (!valid[at] || header_auth(v, v->headers[at], 0)) continue;
        if (memcmp(v->headers[at] + 40, v->headers[best] + 40, 16)) {
            rc = SDFS_AUTH; goto done;
        }
        if (get64(v->headers[at] + 32) > get64(v->headers[best] + 32)) best = at;
        else if (get64(v->headers[at] + 32) == get64(v->headers[best] + 32) &&
                 memcmp(v->headers[at], v->headers[best], HEADER_BYTES)) {
            rc = SDFS_AUTH; goto done;
        }
    }
    if (get64(v->headers[unlocked] + 32) != get64(v->headers[best] + 32)) {
        rc = SDFS_LOCKED; goto done;
    }
    header_info(v, v->headers[best], 0); v->active_slot = best;
    sdfs_crypto_wipe(v->headers, sizeof(v->headers));
    *out = v; return SDFS_OK;
done:
    sdfs_encrypted_close(v);
    return rc;
}
/* A readback is deliberately additional to, not a substitute for, flush. */
static int install_header(struct SdfsEncrypted *v, unsigned slot) {
    if (v->physical.write(v->physical.context, slot * 8, 8, v->headers[0]))
        return SDFS_IO;
    if (v->flush_enabled && v->physical.flush(v->physical.context)) return SDFS_IO;
    if (v->physical.read(v->physical.context, slot * 8, 8, v->headers[1]))
        return SDFS_IO;
    if (memcmp(v->headers[0], v->headers[1], HEADER_BYTES)) return SDFS_AUTH;
    return header_auth(v, v->headers[1], 0);
}
int sdfs_encrypted_format(const struct SdfsIo *physical,
                          const struct SdfsEncryptedFormat *format,
                          const void *password, sdfs_size password_length,
                          const struct SdfsEncryptedHooks *hooks,
                          struct SdfsEncrypted **out) {
    struct SdfsEncrypted *v;
    int rc;
    if (!out) return SDFS_INVALID;
    *out = 0;
    if (!physical_valid(physical)) return SDFS_INVALID;
    v = new_volume(physical, hooks);
    if (!v) return SDFS_NO_MEMORY;
    rc = sdfs_v2_format(physical, format, password, password_length, hooks, &v->compact);
    if (rc) sdfs_encrypted_close(v);
    else *out = v;
    return rc;
}
#ifdef SDFS_ENCRYPTED_LEGACY_TEST
int sdfs_encrypted_format_v1_test(const struct SdfsIo *physical,
                          const struct SdfsEncryptedFormat *format,
                          const void *password, sdfs_size password_length,
                          const struct SdfsEncryptedHooks *hooks,
                          struct SdfsEncrypted **out) {
    struct SdfsEncrypted *v;
    sdfs_u32 rounds, label_length = 0;
    sdfs_u64 block;
    int rc;
    if (!out) return SDFS_INVALID;
    *out = 0;
    if (!physical_valid(physical) || !format ||
        !password_valid(password, password_length) || all_zero(format->uuid, 16))
        return SDFS_INVALID;
    if (physical->flags & SDFS_IO_READ_ONLY || !physical->write) return SDFS_READ_ONLY;
    rounds = format->rounds ? format->rounds : SDFS_CRYPTO_KDF_MIN_ROUNDS;
    if (!rounds_valid(rounds)) return SDFS_INVALID;
    if (format->label) {
        while (label_length < 256 && format->label[label_length]) ++label_length;
        if (label_length == 256) return SDFS_INVALID;
    }
    v = new_volume(physical, hooks);
    if (!v) return SDFS_NO_MEMORY;
    v->info.logical_sector_count = capacity(physical);
    memcpy(v->info.uuid, format->uuid, 16);
    if (label_length) memcpy(v->info.label, format->label, label_length);
    rc = random_bytes(v, v->dak, 32);
    if (!rc) rc = make_header(v, password, password_length, rounds, 1);
    if (rc) goto done;
    /* Invalidate the previous envelope before changing its record area. */
    memset(v->headers[1], 0, HEADER_BYTES);
    for (unsigned slot = 0; slot < 2; ++slot) {
        if (physical->write(physical->context, slot * 8, 8, v->headers[1])) {
            rc = SDFS_IO; goto done;
        }
    }
    if (v->flush_enabled && physical->flush(physical->context)) {
        rc = SDFS_IO; goto done;
    }
    for (block = 0; block < v->info.logical_sector_count / 8; ++block) {
        rc = progress(v);
        if (rc) goto done;
        memset(v->record[0] + META_BYTES, 0, 4096);
        rc = seal_record(v, block, v->record[0], 1);
        if (rc) goto done;
        for (unsigned slot = 0; slot < 2; ++slot) {
            if (physical->write(physical->context,
                    LEGACY_HEADER_SECTORS + block * LEGACY_RECORD_SECTORS + slot * 9, 9, v->record[0])) {
                rc = SDFS_IO; goto done;
            }
        }
    }
    /* Complete data initialization before publishing either keyslot. */
    if (v->flush_enabled && physical->flush(physical->context)) {
        rc = SDFS_IO; goto done;
    }
    rc = install_header(v, 0);
    if (!rc) rc = install_header(v, 1);
    if (!rc) {
        header_info(v, v->headers[0], 0);
        sdfs_crypto_wipe(v->headers, sizeof(v->headers));
        sdfs_crypto_wipe(v->record, sizeof(v->record));
        *out = v; return SDFS_OK;
    }
done:
    sdfs_encrypted_close(v);
    return rc;
}
#endif
int sdfs_encrypted_rekey(struct SdfsEncrypted *v, const void *password,
                         sdfs_size password_length, sdfs_u32 rounds) {
    if (v && v->compact) return sdfs_v2_rekey(v->compact, password, password_length, rounds);
    int rc = enter(v);
    if (rc) return rc;
    if (!rounds) rounds = SDFS_CRYPTO_KDF_MIN_ROUNDS;
    if (!password_valid(password, password_length) || !rounds_valid(rounds)) rc = SDFS_INVALID;
    else if (v->logical.flags & SDFS_IO_READ_ONLY) rc = SDFS_READ_ONLY;
    else if (v->info.generation == MAX64) rc = SDFS_RANGE;
    else rc = make_header(v, password, password_length, rounds, v->info.generation + 1);
    if (!rc) {
        rc = install_header(v, v->active_slot ^ 1U);
        if (!rc) rc = install_header(v, v->active_slot);
        if (rc) { v->poisoned = 1; rc = SDFS_REKEY_UNCERTAIN; }
        else ++v->info.generation;
    }
    sdfs_crypto_wipe(v->headers, sizeof(v->headers));
    v->busy = 0;
    return rc;
}
int sdfs_encrypted_reset_dak(struct SdfsEncrypted *v, const void *password,
                            sdfs_size password_length, sdfs_u32 rounds) {
    int rc;
    if (v && v->compact) return sdfs_v2_reset(v->compact, password, password_length, rounds);
    rc = enter(v);
    if (rc) return rc;
    v->busy = 0;
    return SDFS_UNSUPPORTED;
}
int sdfs_encrypted_reset_step(struct SdfsEncrypted *v, sdfs_u32 block_budget) {
    int rc;
    if (v && v->compact) return sdfs_v2_step(v->compact, block_budget);
    rc = enter(v);
    if (rc) return rc;
    v->busy = 0;
    return SDFS_UNSUPPORTED;
}
int sdfs_encrypted_get_progress(struct SdfsEncrypted *v,
                               struct SdfsEncryptedProgress *out) {
    int rc;
    if (v && v->compact) return sdfs_v2_progress(v->compact, out);
    if (!out) return SDFS_INVALID;
    memset(out, 0, sizeof(*out));
    rc = enter(v);
    if (rc) return rc;
    out->state = SDFS_RESET_IDLE;
    v->busy = 0;
    return SDFS_OK;
}
int sdfs_encrypted_recover(struct SdfsEncrypted *v) {
    int rc;
    if (v && v->compact) return sdfs_v2_recover(v->compact);
    rc = enter(v);
    if (rc) return rc;
    v->busy = 0;
    return SDFS_OK;
}
