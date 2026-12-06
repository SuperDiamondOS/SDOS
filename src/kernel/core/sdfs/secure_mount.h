#ifndef SDOS_SDFS_SECURE_MOUNT_H
#define SDOS_SDFS_SECURE_MOUNT_H
#include "sdfs.h"
int sdfs_secure_prepare(const struct SdfsIo*,struct SdfsIo*,void**,void (*)(const char*));
int sdfs_secure_flush(void*,int);
void sdfs_secure_weak_flush(void*);
int sdfs_secure_identity(void*,const struct SdfsInfo*);
/* Recovery is write-capable: call only after inner/outer identity validation,
   before mounting the engine or initializing users. */
int sdfs_secure_recover(void*,struct SdfsIo*,void (*)(const char*));
int sdfs_secure_bind(void*,struct Sdfs*,const char*,void (*)(void*,int),void*);
void sdfs_secure_close(void*);
int sdfs_data_security(unsigned operation,void*,sdfs_size size);
#endif
