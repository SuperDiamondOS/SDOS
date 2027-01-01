#ifndef SDOS_FS_DISPATCH_H
#define SDOS_FS_DISPATCH_H
#include "user_api.h"
#include "storage_api.h"
void storage_init(void (*print)(const char*));
int storage_control(u32 operation,void* request,usize size);
/* A partition is being moved (STORAGE_PARTITION_PLACE): the computer must stay on. */
int storage_placing(void);
/* 1 means this read-only external/virtual path is handled by dispatch. */
int fs_dispatch_path(const char* path);
int fs_dispatch_metadata(const char* path);
/* 1 not external, 0 permitted, negative STORAGE_* on failure. Ownership and
   protected metadata denial precede STORAGE_MEDIA_READ_ONLY for writes. */
int fs_dispatch_access(const char* path,u32 uid,u32 groups,int write);
int fs_dispatch_stat(const char* path,usize* bytes,int* directory);
int fs_dispatch_list(const char* path,usize index,struct FsDirEntry* entry);
int fs_dispatch_read(const char* path,usize offset,void* data,usize count,usize* read);
#endif
