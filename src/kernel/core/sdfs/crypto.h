#ifndef SDOS_SDFS_CRYPTO_H
#define SDOS_SDFS_CRYPTO_H

#include <stddef.h>
#include <stdint.h>

/* Format-independent building blocks, NOT an encrypted-volume implementation.
   This header does not define a disk layout or enable encrypted SDFS mounts. */
#define SDFS_CRYPTO_KEY_BYTES 32U
#define SDFS_CRYPTO_NONCE_BYTES 12U
#define SDFS_CRYPTO_TAG_BYTES 16U
#define SDFS_CRYPTO_RECORD_MAX (1024U * 1024U)
#define SDFS_CRYPTO_AAD_MAX 65536U
#define SDFS_CRYPTO_PASSWORD_MAX 1024U
#define SDFS_CRYPTO_BINDING_MAX 1024U
#define SDFS_CRYPTO_KDF_MIN_ROUNDS 600000U
#define SDFS_CRYPTO_KDF_MAX_ROUNDS 2000000U
#define SDFS_CRYPTO_OK 0
#define SDFS_CRYPTO_INVALID -1
#define SDFS_CRYPTO_AUTH -2
#define SDFS_CRYPTO_ENTROPY -3
#define SDFS_CRYPTO_CANCELLED -4

/* Exactly zero means every requested byte was supplied by a cryptographic RNG.
   No clock, deterministic /dev/urandom, or fallback PRNG is used here. */
typedef int (*SdfsCryptoRandom)(void* context, void* out, size_t length);
/* Called after bounded KDF work; nonzero cancels and clears the result.
   Do not yield here while holding a filesystem/DMA buffer lock. */
typedef int (*SdfsCryptoProgress)(void* context);

void sdfs_crypto_wipe(void* data, size_t length);
int sdfs_crypto_random(SdfsCryptoRandom random, void* context,
                       void* out, size_t length);

/* The primitive accepts low iteration counts for test vectors. Key wrapping
   below enforces KDF_MIN_ROUNDS. It accepts explicit password bytes, not a
   terminated/truncated string. Outputs must not overlap any input. */
int sdfs_crypto_pbkdf2_sha256(const void* password, size_t password_length,
                             const void* salt, size_t salt_length,
                             uint32_t rounds, unsigned char out[32],
                             SdfsCryptoProgress progress, void* context);
int sdfs_crypto_hkdf_sha256(const void* key, size_t key_length,
                           const void* salt, size_t salt_length,
                           const void* info, size_t info_length,
                           void* out, size_t out_length);

/* Nonce uniqueness under a key is the CALLER'S responsibility. Future record
   integration must not use a crash-rollbackable sector counter as the nonce.
   Buffers must be exclusively owned until return. Encryption/decryption is
   in-place; the data buffer cannot overlap key, nonce, AAD or tag. Open first
   authenticates using private scratch space: on AUTH it leaves ciphertext
   unchanged, never releasing unauthenticated plaintext into the data buffer. */
int sdfs_crypto_seal(const unsigned char key[32], const unsigned char nonce[12],
                     const void* aad, size_t aad_length, void* data,
                     size_t length, unsigned char tag[16]);
int sdfs_crypto_open(const unsigned char key[32], const unsigned char nonce[12],
                     const void* aad, size_t aad_length, void* data,
                     size_t length, const unsigned char tag[16]);

/* In-memory envelope only. Do NOT memcpy this structure to disk. A future
   format must define canonical encoding, authenticated keyslots and commits.
   Binding must include a volume UUID and every security-relevant format field.
   It is never stored by these helpers and must be reproduced for unwrapping. */
struct SdfsCryptoWrappedKey {
    uint32_t rounds;
    unsigned char salt[32], nonce[12], ciphertext[32], tag[16];
};
int sdfs_crypto_wrap_dak(const unsigned char dak[32],
                         const void* password, size_t password_length,
                         uint32_t rounds, const void* binding,
                         size_t binding_length, SdfsCryptoRandom random,
                         void* random_context, SdfsCryptoProgress progress,
                         void* progress_context, struct SdfsCryptoWrappedKey* out);
int sdfs_crypto_unwrap_dak(const struct SdfsCryptoWrappedKey* wrapped,
                           const void* password, size_t password_length,
                           const void* binding, size_t binding_length,
                           SdfsCryptoProgress progress, void* progress_context,
                           unsigned char dak[32]);

#endif
