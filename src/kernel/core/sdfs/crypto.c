#include "crypto.h"
#include "bearssl.h"
#include <string.h>

void sdfs_crypto_wipe(void* data, size_t length) {
    volatile unsigned char* p = data;
    while (length--) *p++ = 0;
}

static int valid(const void* p, size_t n) { return p || !n; }
static const void* input(const void* p) {
    static const unsigned char empty = 0;
    return p ? p : &empty;
}
static int overlaps(const void* a, size_t an, const void* b, size_t bn) {
    uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    if (!an || !bn) return 0;
    if (an > UINTPTR_MAX - x || bn > UINTPTR_MAX - y) return 1;
    return x < y + bn && y < x + an;
}

int sdfs_crypto_random(SdfsCryptoRandom random, void* context,
                       void* out, size_t length) {
    if (!valid(out, length) || length > SDFS_CRYPTO_RECORD_MAX)
        return SDFS_CRYPTO_INVALID;
    if (!length) return SDFS_CRYPTO_OK;
    if (!random || random(context, out, length)) {
        sdfs_crypto_wipe(out, length);
        return SDFS_CRYPTO_ENTROPY;
    }
    return SDFS_CRYPTO_OK;
}

int sdfs_crypto_pbkdf2_sha256(const void* password, size_t password_length,
                             const void* salt, size_t salt_length,
                             uint32_t rounds, unsigned char out[32],
                             SdfsCryptoProgress progress, void* context) {
    br_hmac_key_context key;
    br_hmac_context hmac;
    unsigned char u[32], block[4] = {0, 0, 0, 1};
    int rc = SDFS_CRYPTO_OK;
    if (!out || !valid(password, password_length) || !valid(salt, salt_length) ||
        password_length > SDFS_CRYPTO_PASSWORD_MAX || salt_length > SDFS_CRYPTO_AAD_MAX ||
        !rounds || rounds > SDFS_CRYPTO_KDF_MAX_ROUNDS ||
        overlaps(out, 32, password, password_length) || overlaps(out, 32, salt, salt_length))
        return SDFS_CRYPTO_INVALID;
    br_hmac_key_init(&key, &br_sha256_vtable, input(password), password_length);
    br_hmac_init(&hmac, &key, 32);
    br_hmac_update(&hmac, input(salt), salt_length);
    br_hmac_update(&hmac, block, sizeof(block));
    br_hmac_out(&hmac, u);
    memcpy(out, u, 32);
    for (uint32_t round = 1; round < rounds; round++) {
        br_hmac_init(&hmac, &key, 32);
        br_hmac_update(&hmac, u, 32);
        br_hmac_out(&hmac, u);
        for (size_t i = 0; i < 32; i++) out[i] ^= u[i];
        if (!(round & 1023U) && progress && progress(context)) {
            rc = SDFS_CRYPTO_CANCELLED;
            sdfs_crypto_wipe(out, 32);
            break;
        }
    }
    sdfs_crypto_wipe(&key, sizeof(key));
    sdfs_crypto_wipe(&hmac, sizeof(hmac));
    sdfs_crypto_wipe(u, sizeof(u));
    return rc;
}

int sdfs_crypto_hkdf_sha256(const void* key, size_t key_length,
                           const void* salt, size_t salt_length,
                           const void* info, size_t info_length,
                           void* out, size_t out_length) {
    br_hkdf_context hkdf;
    if (!valid(key, key_length) || !valid(salt, salt_length) ||
        !valid(info, info_length) || !out || !out_length || out_length > 255U * 32U ||
        key_length > SDFS_CRYPTO_AAD_MAX || salt_length > SDFS_CRYPTO_AAD_MAX ||
        info_length > SDFS_CRYPTO_AAD_MAX ||
        overlaps(out, out_length, key, key_length) ||
        overlaps(out, out_length, salt, salt_length) ||
        overlaps(out, out_length, info, info_length)) return SDFS_CRYPTO_INVALID;
    br_hkdf_init(&hkdf, &br_sha256_vtable, input(salt), salt_length);
    br_hkdf_inject(&hkdf, input(key), key_length);
    br_hkdf_flip(&hkdf);
    size_t produced = br_hkdf_produce(&hkdf, input(info), info_length, out, out_length);
    sdfs_crypto_wipe(&hkdf, sizeof(hkdf));
    if (produced != out_length) {
        sdfs_crypto_wipe(out, out_length);
        return SDFS_CRYPTO_INVALID;
    }
    return SDFS_CRYPTO_OK;
}

struct Cipher {
    br_aes_ct_ctr_keys aes;
    br_gcm_context gcm;
};

static int cipher_valid(const unsigned char* key, const unsigned char* nonce,
                        const void* aad, size_t aad_length, const void* data,
                        size_t length, const unsigned char* tag, int encrypt) {
    if (!key || !nonce || !tag || !valid(aad, aad_length) || !valid(data, length) ||
        aad_length > SDFS_CRYPTO_AAD_MAX || length > SDFS_CRYPTO_RECORD_MAX ||
        overlaps(data, length, key, 32) || overlaps(data, length, nonce, 12) ||
        overlaps(data, length, aad, aad_length) || overlaps(data, length, tag, 16)) return 0;
    if (encrypt && (overlaps(tag, 16, key, 32) || overlaps(tag, 16, nonce, 12) ||
                    overlaps(tag, 16, aad, aad_length))) return 0;
    return 1;
}

static void cipher_start(struct Cipher* c, const unsigned char key[32],
                          const unsigned char nonce[12], const void* aad,
                          size_t aad_length) {
    br_aes_ct_ctr_init(&c->aes, key, 32);
    br_gcm_init(&c->gcm, &c->aes.vtable, &br_ghash_ctmul32);
    br_gcm_reset(&c->gcm, nonce, 12);
    if (aad_length) br_gcm_aad_inject(&c->gcm, aad, aad_length);
    br_gcm_flip(&c->gcm);
}

int sdfs_crypto_seal(const unsigned char key[32], const unsigned char nonce[12],
                     const void* aad, size_t aad_length, void* data,
                     size_t length, unsigned char tag[16]) {
    struct Cipher c;
    if (!cipher_valid(key, nonce, aad, aad_length, data, length, tag, 1))
        return SDFS_CRYPTO_INVALID;
    cipher_start(&c, key, nonce, aad, aad_length);
    if (length) br_gcm_run(&c.gcm, 1, data, length);
    br_gcm_get_tag(&c.gcm, tag);
    sdfs_crypto_wipe(&c, sizeof(c));
    return SDFS_CRYPTO_OK;
}

int sdfs_crypto_open(const unsigned char key[32], const unsigned char nonce[12],
                     const void* aad, size_t aad_length, void* data,
                     size_t length, const unsigned char tag[16]) {
    struct Cipher c;
    unsigned char scratch[256];
    if (!cipher_valid(key, nonce, aad, aad_length, data, length, tag, 0))
        return SDFS_CRYPTO_INVALID;
    cipher_start(&c, key, nonce, aad, aad_length);
    /* Verify in private scratch space before changing the caller's buffer. */
    for (size_t at = 0; at < length;) {
        size_t n = length - at;
        if (n > sizeof(scratch)) n = sizeof(scratch);
        memcpy(scratch, (unsigned char*)data + at, n);
        br_gcm_run(&c.gcm, 0, scratch, n);
        at += n;
    }
    int authenticated = br_gcm_check_tag(&c.gcm, tag) != 0;
    sdfs_crypto_wipe(scratch, sizeof(scratch));
    sdfs_crypto_wipe(&c, sizeof(c));
    if (!authenticated) return SDFS_CRYPTO_AUTH;
    cipher_start(&c, key, nonce, aad, aad_length);
    if (length) br_gcm_run(&c.gcm, 0, data, length);
    sdfs_crypto_wipe(&c, sizeof(c));
    return SDFS_CRYPTO_OK;
}

static int wrapping_valid(const void* password, size_t password_length,
                          uint32_t rounds, const void* binding, size_t length) {
    return password && password_length && password_length <= SDFS_CRYPTO_PASSWORD_MAX &&
           rounds >= SDFS_CRYPTO_KDF_MIN_ROUNDS && rounds <= SDFS_CRYPTO_KDF_MAX_ROUNDS &&
           binding && length >= 16U && length <= SDFS_CRYPTO_BINDING_MAX;
}

static size_t wrap_aad(unsigned char* aad, const struct SdfsCryptoWrappedKey* wrapped,
                        const void* binding, size_t length) {
    static const unsigned char domain[12] = {'S','D','F','S','-','D','A','K','-','V','1',0};
    memcpy(aad, domain, sizeof(domain));
    for (unsigned i = 0; i < 4; i++) aad[12 + i] = (unsigned char)(wrapped->rounds >> (24 - 8 * i));
    memcpy(aad + 16, wrapped->salt, 32);
    memcpy(aad + 48, binding, length);
    return 48 + length;
}

int sdfs_crypto_wrap_dak(const unsigned char dak[32],
                         const void* password, size_t password_length,
                         uint32_t rounds, const void* binding,
                         size_t binding_length, SdfsCryptoRandom random,
                         void* random_context, SdfsCryptoProgress progress,
                         void* progress_context, struct SdfsCryptoWrappedKey* out) {
    struct SdfsCryptoWrappedKey wrapped;
    unsigned char kek[32], aad[48 + SDFS_CRYPTO_BINDING_MAX];
    if (!dak || !out || !wrapping_valid(password, password_length, rounds, binding, binding_length) ||
        overlaps(out, sizeof(*out), dak, 32) || overlaps(out, sizeof(*out), password, password_length) ||
        overlaps(out, sizeof(*out), binding, binding_length)) return SDFS_CRYPTO_INVALID;
    memset(&wrapped, 0, sizeof(wrapped));
    wrapped.rounds = rounds;
    int rc = sdfs_crypto_random(random, random_context, wrapped.salt, sizeof(wrapped.salt));
    if (!rc) rc = sdfs_crypto_random(random, random_context, wrapped.nonce, sizeof(wrapped.nonce));
    if (!rc) rc = sdfs_crypto_pbkdf2_sha256(password, password_length, wrapped.salt, sizeof(wrapped.salt),
                                           rounds, kek, progress, progress_context);
    if (!rc) {
        size_t n = wrap_aad(aad, &wrapped, binding, binding_length);
        memcpy(wrapped.ciphertext, dak, 32);
        rc = sdfs_crypto_seal(kek, wrapped.nonce, aad, n, wrapped.ciphertext, 32, wrapped.tag);
    }
    if (!rc) memcpy(out, &wrapped, sizeof(wrapped));
    else sdfs_crypto_wipe(out, sizeof(*out));
    sdfs_crypto_wipe(&wrapped, sizeof(wrapped));
    sdfs_crypto_wipe(kek, sizeof(kek));
    sdfs_crypto_wipe(aad, sizeof(aad));
    return rc;
}

int sdfs_crypto_unwrap_dak(const struct SdfsCryptoWrappedKey* wrapped,
                           const void* password, size_t password_length,
                           const void* binding, size_t binding_length,
                           SdfsCryptoProgress progress, void* progress_context,
                           unsigned char dak[32]) {
    unsigned char kek[32], plaintext[32], aad[48 + SDFS_CRYPTO_BINDING_MAX];
    if (!wrapped || !dak || overlaps(dak, 32, wrapped, sizeof(*wrapped)) ||
        overlaps(dak, 32, password, password_length) || overlaps(dak, 32, binding, binding_length))
        return SDFS_CRYPTO_INVALID;
    sdfs_crypto_wipe(dak, 32);
    if (!wrapping_valid(password, password_length, wrapped->rounds, binding, binding_length))
        return SDFS_CRYPTO_INVALID;
    int rc = sdfs_crypto_pbkdf2_sha256(password, password_length, wrapped->salt, sizeof(wrapped->salt),
                                       wrapped->rounds, kek, progress, progress_context);
    if (!rc) {
        size_t n = wrap_aad(aad, wrapped, binding, binding_length);
        memcpy(plaintext, wrapped->ciphertext, 32);
        rc = sdfs_crypto_open(kek, wrapped->nonce, aad, n, plaintext, 32, wrapped->tag);
    }
    if (!rc) memcpy(dak, plaintext, 32);
    sdfs_crypto_wipe(kek, sizeof(kek));
    sdfs_crypto_wipe(plaintext, sizeof(plaintext));
    sdfs_crypto_wipe(aad, sizeof(aad));
    return rc;
}
