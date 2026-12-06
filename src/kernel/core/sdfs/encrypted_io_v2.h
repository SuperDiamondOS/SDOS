#ifndef SDOS_SDFS_ENCRYPTED_IO_V2_H
#define SDOS_SDFS_ENCRYPTED_IO_V2_H
#include "encrypted_io.h"
struct SdfsEncryptedV2;
int sdfs_v2_probe(const struct SdfsIo*,struct SdfsEncryptedInfo*);
int sdfs_v2_format(const struct SdfsIo*,const struct SdfsEncryptedFormat*,const void*,sdfs_size,const struct SdfsEncryptedHooks*,struct SdfsEncryptedV2**);
int sdfs_v2_open(const struct SdfsIo*,const void*,sdfs_size,const struct SdfsEncryptedHooks*,struct SdfsEncryptedV2**);
const struct SdfsIo* sdfs_v2_io(struct SdfsEncryptedV2*);
int sdfs_v2_info(struct SdfsEncryptedV2*,struct SdfsEncryptedInfo*);
int sdfs_v2_flush_mode(struct SdfsEncryptedV2*,int);
int sdfs_v2_rekey(struct SdfsEncryptedV2*,const void*,sdfs_size,sdfs_u32);
int sdfs_v2_reset(struct SdfsEncryptedV2*,const void*,sdfs_size,sdfs_u32);
int sdfs_v2_step(struct SdfsEncryptedV2*,sdfs_u32);
int sdfs_v2_progress(struct SdfsEncryptedV2*,struct SdfsEncryptedProgress*);
int sdfs_v2_recover(struct SdfsEncryptedV2*);
void sdfs_v2_close(struct SdfsEncryptedV2*);
#endif
