#ifndef SDFS_READONLY_IMAGE_H
#define SDFS_READONLY_IMAGE_H
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include "sdfs.h"
#include "encrypted_io.h"

struct SmImage {
    int fd, source_fd, private_copy, engine_error;
    uint64_t base, bytes;
    struct stat source_identity;
    struct Sdfs *fs;
    struct SdfsEncrypted *encrypted;
    uid_t uid;
    gid_t gid;
};
/* Ordinary image files only. size==0 means the remainder after offset.
   Recovery is performed exclusively in a private, unlinked temporary file. */
int sm_image_open(struct SmImage *,const char *path,uint64_t offset,uint64_t size,int recover_copy);
void sm_image_close(struct SmImage *);
int sm_getattr(struct SmImage *,const char *,struct stat *);
int sm_read(struct SmImage *,const char *,void *,size_t,off_t);
int sm_open_file(struct SmImage *,const char *,int flags);
int sm_statfs(struct SmImage *,struct statvfs *);
int sm_errno(int engine_result);
const char *sm_engine_error(int engine_result);
#endif
