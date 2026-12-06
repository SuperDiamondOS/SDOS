#ifndef SDOS_ENCRYPTION_PROVIDER_H
#define SDOS_ENCRYPTION_PROVIDER_H
#include "storage_crypto.h"

#define STORAGE_CRYPTO_MAX_BUDGET 4U
/* Kernel-only, filesystem-neutral registration. Callers hold the kernel
   critical context; callbacks must not yield. Ops/context must outlive the
   registration. Registry lifecycle and dispatch are serialized.
   snapshot MUST NOT perform I/O. All return STORAGE_* results. No keys cross
   this interface. unregister must precede freeing the provider context. */
struct StorageEncryptionProvider {
    int (*snapshot)(void*,struct StorageEncryptionRequest*);
    int (*reset_dak)(void*,const unsigned char*,unsigned);
    int (*step)(void*,unsigned);
};
int storage_crypto_register(const char* mount_path,const char* name,
                            const struct StorageEncryptionProvider*,void* context);
int storage_crypto_unregister(const char* mount_path,void* context);
int storage_crypto_control(unsigned operation,void* request,__SIZE_TYPE__ size);
int storage_crypto_password_valid(const unsigned char*,unsigned);
#endif
