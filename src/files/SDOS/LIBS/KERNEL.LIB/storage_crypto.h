#ifndef SDOS_STORAGE_CRYPTO_H
#define SDOS_STORAGE_CRYPTO_H
#define STORAGE_DATA_SECURITY 25U
#define STORAGE_DATA_REKEY 26U
#define STORAGE_DATA_ENCRYPTED 1U
#define STORAGE_DATA_DEFAULT_KEY 2U
#define STORAGE_DATA_WEAK_DURABILITY 4U
#define STORAGE_DATA_REKEY_UNCERTAIN (-20)
#define STORAGE_CRYPTO_INFO 27U
#define STORAGE_RESET_DAK 28U
#define STORAGE_CRYPTO_STEP 29U
#define STORAGE_CRYPTO_GET_PROGRESS 30U
#define STORAGE_CRYPTO_VERSION 1U
#define STORAGE_CRYPTO_IDLE 0U
#define STORAGE_CRYPTO_CONVERT 1U
#define STORAGE_CRYPTO_FINALIZE 2U
#define STORAGE_CRYPTO_DONE 3U
#define STORAGE_CRYPTO_ERROR 4U
#define STORAGE_CRYPTO_ENCRYPTED 1U
#define STORAGE_CRYPTO_DEFAULT_KEY 2U
#define STORAGE_CRYPTO_WEAK_DURABILITY 4U
#define STORAGE_CRYPTO_READ_ONLY 8U
#define STORAGE_CRYPTO_CAN_RESET 16U
#define STORAGE_CRYPTO_RESUMABLE 32U
/* INFO and GET_PROGRESS are snapshots: no I/O, recovery, or advancement.
   RESET_DAK starts rotation; STEP advances at most budget logical blocks
   (1..4). The caller must yield between STEP calls, outside the kernel.
   completed/total count logical blocks (4096 bytes for SDFS), not bytes.
   WEAK_DURABILITY describes normal I/O, not reset: CAN_RESET may be present
   with WEAK_DURABILITY because reset always requires physical barriers.
   Mutations require superadmin. Passwords must be 8..127 printable ASCII
   bytes, excluding KRNL_DEFAULTPASS. Only RESET_DAK consumes the password.
   mount_path names a registered mount; provider is output, never key data.
   Initialize size/version, zero reserved, and wipe the whole request after
   use. Successful queries return zero even when result carries a latched
   failure. ERROR/uncertain completion requires reboot, never an unsafe retry. */
struct StorageEncryptionRequest {
    unsigned size,version,flags,state,budget,password_length;
    unsigned long long completed,total,generation;
    int result;
    unsigned reserved;
    char mount_path[128],provider[32];
    unsigned char password[128];
};
/* Fixed-size extension of storage_control. Passwords never appear in paths,
   command lines, logs, or the account database. Caller must wipe the request. */
struct StorageDataSecurity {
    unsigned size, flags, password_length;
    unsigned char password[128];
};
#endif
