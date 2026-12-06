#ifndef SDOS_SDFS_ENCRYPTED_IO_H
#define SDOS_SDFS_ENCRYPTED_IO_H

#include "sdfs.h"
#include "crypto.h"

/* Experimental encrypted block envelope v2, independent of the logical FS.
   Legacy v1 images remain readable without an in-place format conversion.
   No anti-rollback protection or nonjournal power-loss guarantee. */
#define SDFS_ENCRYPTED_VERSION 2U
#define SDFS_ENCRYPTED_MAGIC "SDFSE1\r\n"
#define SDFS_ENCRYPTED_HEADER_SECTORS 16U
#define SDFS_ENCRYPTED_SLOT_SECTORS 9U
#define SDFS_ENCRYPTED_RECORD_SECTORS 9U
#define SDFS_ENCRYPTED_DATA_SECTOR 32U

/* Private extension results; deliberately do not change enum SdfsResult. */
#define SDFS_LOCKED (-40)
#define SDFS_AUTH (-41)
#define SDFS_ENTROPY (-42)
#define SDFS_CANCELLED (-43)
#define SDFS_REKEY_UNCERTAIN (-44)
#define SDFS_ENCRYPTED_INFO_UNVERIFIED 1U
#define SDFS_ENCRYPTED_INFO_NO_FLUSH 2U
#define SDFS_ENCRYPTED_INFO_READ_ONLY 4U
#define SDFS_ENCRYPTED_INFO_ROTATING 8U
#define SDFS_ENCRYPTED_INFO_CAN_RESET 16U
#define SDFS_ENCRYPTED_INFO_REPLAY 32U
#define SDFS_RESET_IDLE 0U
#define SDFS_RESET_CONVERT 1U
#define SDFS_RESET_FINALIZE 2U
struct SdfsEncryptedProgress {
    sdfs_u32 state;
    int error;
    sdfs_u64 completed_blocks, total_blocks, key_epoch;
};

struct SdfsEncrypted;
struct SdfsEncryptedHooks {
    SdfsCryptoRandom random;
    void *random_context;
    SdfsCryptoProgress progress;
    void *progress_context;
};
struct SdfsEncryptedFormat {
    sdfs_u8 uuid[16]; /* Caller-supplied nonzero unique volume identity. */
    const char *label; /* Public UTF-8 bytes, <=255, not secret. */
    sdfs_u32 rounds; /* 0 => 600000; otherwise crypto min..max inclusive. */
};
struct SdfsEncryptedInfo {
    sdfs_u32 version, flags;
    sdfs_u64 generation, logical_sector_count;
    sdfs_u8 uuid[16];
    char label[256];
};

/* Probe reads only the two physical headers, never runs a KDF. Returned
   identity is UNAUTHENTICATED display information until open succeeds.
   NOT_FOUND means neither slot has envelope magic, not permission to fall
   back to plaintext after an encrypted open failure. */
int sdfs_encrypted_probe(const struct SdfsIo *physical,
                         struct SdfsEncryptedInfo *out);

/* Format destroys this callback volume only, initializes all logical blocks
   to authenticated zeroes, and returns an open wrapper on success. Logical
   sectors = floor((physical sectors - 32)/9)*8. No filesystem is created.
   A failed destructive format leaves unspecified media and *out == NULL.
   No flush callback is invented: without one, durability is not promised. */
int sdfs_encrypted_format(const struct SdfsIo *physical,
                          const struct SdfsEncryptedFormat *format,
                          const void *password, sdfs_size password_length,
                          const struct SdfsEncryptedHooks *hooks,
                          struct SdfsEncrypted **out);
int sdfs_encrypted_open(const struct SdfsIo *physical,
                        const void *password, sdfs_size password_length,
                        const struct SdfsEncryptedHooks *hooks,
                        struct SdfsEncrypted **out);

/* Borrowed until close. Context/allocator/flags/flush are adapted correctly;
   physical callback context and hooks must outlive the wrapper. Random may
   be absent for read-only access; every write fails closed without it.
   Calls must be serialized, including close; callback reentry returns BUSY.
   On authentication/I/O failure during a read the entire output is cleared.
   V2 has one home record per block and a bounded shared redo journal.
   Open never writes: a committed pending record is overlaid on reads until
   explicit recovery. Writes may partially complete across records.
   Enabled flush callbacks order journal/data commits; absent or disabled
   physical flush provides no power-loss durability guarantee. */
const struct SdfsIo *sdfs_encrypted_io(struct SdfsEncrypted *volume);
int sdfs_encrypted_get_info(struct SdfsEncrypted *volume,
                            struct SdfsEncryptedInfo *out);
/* Disable or restore the originally supplied flush callback. A missing
   physical flush can never be enabled. Caller must quiesce/unmount the FS
   before changing this: engines may copy SdfsIo at mount time. */
int sdfs_encrypted_set_flush(struct SdfsEncrypted *volume, int enabled);

/* Rekey changes only headers, not the DAK or encrypted data records. An old
   keyslot plus its password (including a public factory image) still reveals
   the DAK, allowing its holder to decrypt later records.
   This is password rewrapping, NOT secure reprovisioning or DAK rotation.
   Requires a writable physical volume. Each slot is written, optionally flushed,
   read back and authenticated. A success replaces both visible keyslots.
   With enabled real flush this also durably revokes the old password on
   current media. INFO_NO_FLUSH explicitly signals WEAK durability: readback
   is NOT a barrier and power loss can restore either previous keyslot.
   Before any header write, errors leave the old slots unchanged. After any
   write/flush error returns REKEY_UNCERTAIN and poisons this handle; close and
   reopen, trying new then old password. Do not retry on the same handle.
   Open chooses the highest authenticated surviving generation. One torn
   slot may be recovered using the other; rolling back/deleting newer slots
   can restore an old password, hence this format is NOT anti-rollback. */
int sdfs_encrypted_rekey(struct SdfsEncrypted *volume,
                         const void *password, sdfs_size password_length,
                         sdfs_u32 rounds);

/* Format v2 only. Reset requires a real successful physical flush barrier.
   Start persists both keys under the NEW password, not under the old DAK.
   Logical writes are blocked until bounded steps finish. Progress is durable
   and may lag already-converted records after power loss; stepping is idempotent.
   Open reads only: validate filesystem identity before explicit recovery/steps. */
int sdfs_encrypted_reset_dak(struct SdfsEncrypted*,const void*,sdfs_size,sdfs_u32);
int sdfs_encrypted_reset_step(struct SdfsEncrypted*,sdfs_u32 block_budget);
int sdfs_encrypted_get_progress(struct SdfsEncrypted*,struct SdfsEncryptedProgress*);
int sdfs_encrypted_recover(struct SdfsEncrypted*);

/* Does not flush or close caller-owned physical storage. Unmount logical FS
   first, sync explicitly if needed. Wipes DAK and scratch before freeing. */
void sdfs_encrypted_close(struct SdfsEncrypted *volume);

#endif
