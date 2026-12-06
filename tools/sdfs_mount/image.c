#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include "image.h"
#include "sdfs_host.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

int sm_errno(int r) {
    switch(r) {
    case SDFS_OK:return 0;
    case SDFS_NOT_FOUND:return -ENOENT;
    case SDFS_NO_MEMORY:return -ENOMEM;
    case SDFS_READ_ONLY:return -EROFS;
    case SDFS_NOT_DIR:return -ENOTDIR;
    case SDFS_IS_DIR:return -EISDIR;
    case SDFS_RANGE:return -EOVERFLOW;
    case SDFS_INVALID:return -EINVAL;
    case SDFS_UNSUPPORTED:return -EOPNOTSUPP;
    case SDFS_BUSY:return -EBUSY;
    case SDFS_NEEDS_REPLAY:return -EUCLEAN;
    case SDFS_LOCKED:return -EACCES;
    case SDFS_AUTH:return -EACCES;
    default:return -EIO;
    }
}
const char *sm_engine_error(int r) {
    switch(r) {
    case SDFS_OK:return "valid SDFS filesystem";
    case SDFS_INVALID:return "not an SDFS filesystem or invalid volume bounds";
    case SDFS_IO:return "image I/O failed, or source image changed while in use";
    case SDFS_CORRUPT:return "SDFS metadata/checksum/ownership validation failed; no repair attempted";
    case SDFS_UNSUPPORTED:return "unsupported SDFS format/features";
    case SDFS_NO_MEMORY:return "not enough memory to validate this filesystem";
    case SDFS_NEEDS_REPLAY:return "journal replay required; retry with --recover-copy (source remains read-only)";
    case SDFS_LOCKED:return "encrypted SDFS requires SDFS_PASSWORD or SDFS_PASSWORD_FILE";
    case SDFS_AUTH:return "encrypted SDFS authentication failed; wrong password or damaged image";
    case SDFS_ENTROPY:return "OS cryptographic randomness unavailable; operation refused";
    default:return "SDFS operation failed";
    }
}
static int unchanged(struct SmImage *m) {
    struct stat now;
    if(fstat(m->source_fd,&now))return 0;
    return now.st_dev==m->source_identity.st_dev && now.st_ino==m->source_identity.st_ino &&
        now.st_size==m->source_identity.st_size &&
        now.st_mtim.tv_sec==m->source_identity.st_mtim.tv_sec &&
        now.st_mtim.tv_nsec==m->source_identity.st_mtim.tv_nsec &&
        now.st_ctim.tv_sec==m->source_identity.st_ctim.tv_sec &&
        now.st_ctim.tv_nsec==m->source_identity.st_ctim.tv_nsec;
}
static int exact_io(int fd,uint64_t offset,void *buffer,size_t bytes,int writing) {
    unsigned char *p=buffer;
    if(offset>INT64_MAX || bytes>(uint64_t)INT64_MAX-offset)return -EOVERFLOW;
    while(bytes) {
        size_t chunk=bytes>1048576?1048576:bytes;
        ssize_t n=writing?pwrite(fd,p,chunk,(off_t)offset):pread(fd,p,chunk,(off_t)offset);
        if(n<0 && errno==EINTR)continue;
        if(n<0)return -errno;
        if(!n)return -EIO;
        p+=n; bytes-=(size_t)n; offset+=(size_t)n;
    }
    return 0;
}
static int transfer(struct SmImage *m,sdfs_u64 sector,sdfs_u32 count,void *buffer,int writing) {
    uint64_t bytes=(uint64_t)count*512;
    if(sector>m->bytes/512 || count>m->bytes/512-sector || bytes>SIZE_MAX)return SDFS_RANGE;
    if(writing && !m->private_copy)return SDFS_READ_ONLY;
    if(!m->private_copy && !unchanged(m))return SDFS_IO;
    return exact_io(m->fd,m->base+sector*512,buffer,(size_t)bytes,writing)?SDFS_IO:SDFS_OK;
}
static int image_read(void *ctx,sdfs_u64 sector,sdfs_u32 count,void *out) {
    return transfer(ctx,sector,count,out,0);
}
static int image_write(void *ctx,sdfs_u64 sector,sdfs_u32 count,const void *in) {
    return transfer(ctx,sector,count,(void *)in,1);
}
static int image_flush(void *ctx) {
    struct SmImage *m=ctx;
    return m->private_copy && !fsync(m->fd)?SDFS_OK:SDFS_IO;
}
static void *image_alloc(void *ctx,sdfs_size bytes) { (void)ctx; return malloc(bytes); }
static void image_free(void *ctx,void *p) { (void)ctx; free(p); }
static struct SdfsIo engine_io(struct SmImage *m,int write_private) {
    struct SdfsIo io={0};
    io.context=m; io.sector_count=m->bytes/512; io.read=image_read;
    io.flags=write_private?0:SDFS_IO_READ_ONLY;
    io.write=write_private?image_write:NULL; io.flush=write_private?image_flush:NULL;
    io.alloc=image_alloc; io.free=image_free; return io;
}
static int copy_private(struct SmImage *m) {
    const char *dir=getenv("TMPDIR"); char *name; int fd,r=0;
    unsigned char buffer[65536]; uint64_t at=0;
    if(!dir || !*dir)dir="/tmp";
    if(strlen(dir)>SIZE_MAX-40)return -ENAMETOOLONG;
    name=malloc(strlen(dir)+40); if(!name)return -ENOMEM;
    sprintf(name,"%s/sdfs-recovery.XXXXXX",dir);
    fd=mkstemp(name);
    if(fd<0) { r=-errno; free(name); return r; }
    if(unlink(name)) { r=-errno; close(fd); free(name); return r; }
    free(name);
    if(fcntl(fd,F_SETFD,FD_CLOEXEC)<0) { r=-errno; close(fd); return r; }
    while(at<m->bytes) {
        size_t take=m->bytes-at>sizeof(buffer)?sizeof(buffer):(size_t)(m->bytes-at);
        r=exact_io(m->source_fd,m->base+at,buffer,take,0);
        if(!r)r=exact_io(fd,at,buffer,take,1);
        if(r)break;
        at+=take;
    }
    if(!r && !unchanged(m))r=-EBUSY;
    if(!r && fsync(fd))r=-errno;
    if(r) { close(fd); return r; }
    m->fd=fd; m->base=0; m->private_copy=1;
    return 0;
}
void sm_image_close(struct SmImage *m) {
    if(m->fs) { sdfs_unmount(m->fs); m->fs=NULL; }
    sdfs_encrypted_close(m->encrypted); m->encrypted=NULL;
    if(m->fd>=0 && m->fd!=m->source_fd)close(m->fd);
    if(m->source_fd>=0)close(m->source_fd);
    m->fd=m->source_fd=-1;
}
int sm_image_open(struct SmImage *m,const char *path,uint64_t offset,uint64_t size,int recover_copy) {
    struct stat before; struct SdfsIo io; int fd,r,flags=O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK;
    struct SdfsEncryptedInfo envelope;
    struct SdfsEncryptedHooks hooks={sdfs_host_random,NULL,NULL,NULL};
    unsigned char password[SDFS_CRYPTO_PASSWORD_MAX+3]={0};
    size_t password_length=0;
    int is_encrypted;
    memset(m,0,sizeof(*m)); m->fd=m->source_fd=-1; m->uid=getuid(); m->gid=getgid();
    if(!path || (offset&511) || (size&511))return -EINVAL;
    /* Reject special files before opening, then verify the opened inode too. */
    if(lstat(path,&before))return -errno;
    if(!S_ISREG(before.st_mode))return -EINVAL;
#ifdef O_NOATIME
    fd=open(path,flags|O_NOATIME);
    if(fd<0 && (errno==EPERM || errno==EINVAL || errno==EOPNOTSUPP))fd=open(path,flags);
#else
    fd=open(path,flags);
#endif
    if(fd<0)return -errno;
    m->fd=m->source_fd=fd;
    if(fstat(fd,&m->source_identity)) { r=-errno; goto fail; }
    if(!S_ISREG(m->source_identity.st_mode) || before.st_dev!=m->source_identity.st_dev ||
       before.st_ino!=m->source_identity.st_ino || m->source_identity.st_size<0) { r=-EINVAL; goto fail; }
    if(flock(fd,LOCK_SH|LOCK_NB)) { r=-errno; goto fail; }
    if(offset>(uint64_t)m->source_identity.st_size) { r=-EINVAL; goto fail; }
    if(!size)size=(uint64_t)m->source_identity.st_size-offset;
    if(!size || (size&511) || size>(uint64_t)m->source_identity.st_size-offset) { r=-EINVAL; goto fail; }
    m->base=offset; m->bytes=size;
    io=engine_io(m,0);
    m->engine_error=sdfs_encrypted_probe(&io,&envelope);
    is_encrypted=m->engine_error==SDFS_OK;
    if(is_encrypted) {
        m->engine_error=sdfs_host_password(password,&password_length,0);
        if(m->engine_error) { r=sm_errno(m->engine_error); goto fail; }
    } else if(m->engine_error!=SDFS_NOT_FOUND) { r=sm_errno(m->engine_error); goto fail; }
    m->engine_error=0;
    if(recover_copy) {
        r=copy_private(m); if(r)goto fail;
        io=engine_io(m,1);
        if(is_encrypted) {
            m->engine_error=sdfs_encrypted_open(&io,password,password_length,&hooks,&m->encrypted);
            if(m->engine_error==SDFS_LOCKED)m->engine_error=SDFS_AUTH;
            if(!m->engine_error)m->engine_error=sdfs_host_check_io_identity(m->encrypted);
            if(!m->engine_error)m->engine_error=sdfs_encrypted_recover(m->encrypted);
            if(m->engine_error) { r=sm_errno(m->engine_error); goto fail; }
            io=*sdfs_encrypted_io(m->encrypted);
        }
        m->engine_error=sdfs_mount(&io,&m->fs);
        if(!m->engine_error)m->engine_error=sdfs_host_check_identity(m->fs,m->encrypted);
        if(!m->engine_error)m->engine_error=sdfs_sync(m->fs);
        if(m->engine_error) { r=sm_errno(m->engine_error); goto fail; }
        sdfs_unmount(m->fs); m->fs=NULL;
        sdfs_encrypted_close(m->encrypted); m->encrypted=NULL;
    }
    io=engine_io(m,0);
    if(is_encrypted) {
        m->engine_error=sdfs_encrypted_open(&io,password,password_length,NULL,&m->encrypted);
        if(m->engine_error==SDFS_LOCKED)m->engine_error=SDFS_AUTH;
        if(m->engine_error) { r=sm_errno(m->engine_error); goto fail; }
        io=*sdfs_encrypted_io(m->encrypted);
    }
    m->engine_error=sdfs_mount(&io,&m->fs);
    if(!m->engine_error)m->engine_error=sdfs_host_check_identity(m->fs,m->encrypted);
    if(m->engine_error) { r=sm_errno(m->engine_error); goto fail; }
    if(!unchanged(m)) { r=-EBUSY; goto fail; }
    sdfs_crypto_wipe(password,sizeof(password));
    return 0;
fail:
    sdfs_crypto_wipe(password,sizeof(password));
    sm_image_close(m); return r;
}
static int timestamp(struct SmImage *m,const char *path,const char *name,struct timespec *out) {
    unsigned char bytes[8]; sdfs_u64 size; struct tm t={0},check; time_t value;
    int r=sdfs_getattr(m->fs,path,name,bytes,sizeof(bytes),&size);
    if(r==SDFS_NOT_FOUND || r==SDFS_BUFFER_SMALL || (!r && size!=8))return 0;
    if(r)return sm_errno(r);
    t.tm_year=(bytes[0]|(unsigned)bytes[1]<<8)-1900; t.tm_mon=bytes[2]-1;
    t.tm_mday=bytes[3]; t.tm_hour=bytes[4]; t.tm_min=bytes[5]; t.tm_sec=bytes[6]; t.tm_isdst=-1;
    if(t.tm_year<70 || t.tm_year>8099 || t.tm_mon<0 || t.tm_mon>11 ||
       t.tm_mday<1 || t.tm_mday>31 || t.tm_hour>23 || t.tm_min>59 || t.tm_sec>59 || bytes[7]>99)return 0;
    check=t; value=mktime(&t);
    if(value==(time_t)-1 || t.tm_year!=check.tm_year || t.tm_mon!=check.tm_mon ||
       t.tm_mday!=check.tm_mday || t.tm_hour!=check.tm_hour || t.tm_min!=check.tm_min ||
       t.tm_sec!=check.tm_sec)return 0;
    out->tv_sec=value; out->tv_nsec=(long)bytes[7]*10000000L; return 0;
}
int sm_getattr(struct SmImage *m,const char *path,struct stat *out) {
    struct SdfsStat st; int r=sdfs_stat(m->fs,path,&st);
    if(r)return sm_errno(r);
    if(st.size>INT64_MAX || sizeof(off_t)<8)return -EOVERFLOW;
    memset(out,0,sizeof(*out)); out->st_ino=(ino_t)st.id;
    if((sdfs_u64)out->st_ino!=st.id)return -EOVERFLOW;
    out->st_uid=m->uid; out->st_gid=m->gid; out->st_blksize=4096;
    out->st_mode=st.type==SDFS_DIRECTORY?(S_IFDIR|0555):(S_IFREG|0444);
    out->st_nlink=st.type==SDFS_DIRECTORY?2:1; out->st_size=(off_t)st.size;
    /* The engine does not expose per-file allocated blocks. Do not invent a
       dense size for sparse files; zero means unavailable in this basic tool. */
    r=timestamp(m,path,"mtime",&out->st_mtim);
    if(!r)r=timestamp(m,path,"atime",&out->st_atim);
    if(!r)r=timestamp(m,path,"ctime",&out->st_ctim);
    return r;
}
int sm_read(struct SmImage *m,const char *path,void *out,size_t bytes,off_t offset) {
    sdfs_size got=0; int r;
    if(offset<0)return -EINVAL;
    if(bytes>INT_MAX)bytes=INT_MAX;
    r=sdfs_read(m->fs,path,(sdfs_u64)offset,out,bytes,&got);
    return r?sm_errno(r):(int)got;
}
int sm_open_file(struct SmImage *m,const char *path,int flags) {
    struct SdfsStat st; int r;
    if((flags&O_ACCMODE)!=O_RDONLY || (flags&(O_TRUNC|O_APPEND|O_CREAT)))return -EROFS;
    r=sdfs_stat(m->fs,path,&st);
    if(r)return sm_errno(r);
    return st.type==SDFS_DIRECTORY?-EISDIR:0;
}
int sm_statfs(struct SmImage *m,struct statvfs *out) {
    struct SdfsInfo info; int r=sdfs_info(m->fs,&info);
    if(r)return sm_errno(r);
    memset(out,0,sizeof(*out)); out->f_bsize=out->f_frsize=4096;
    out->f_blocks=info.total_blocks; out->f_bfree=out->f_bavail=info.free_blocks;
    if((sdfs_u64)out->f_blocks!=info.total_blocks || (sdfs_u64)out->f_bfree!=info.free_blocks)return -EOVERFLOW;
    out->f_flag=ST_RDONLY|ST_NOSUID; out->f_namemax=255;
    return 0;
}
