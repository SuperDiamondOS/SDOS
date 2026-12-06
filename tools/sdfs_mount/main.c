#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#define FUSE_USE_VERSION 31
#include <fuse.h>
#include "image.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static struct SmImage *current(void) { return fuse_get_context()->private_data; }
static void *mount_init(struct fuse_conn_info *connection,struct fuse_config *config) {
    (void)connection;
    config->use_ino=1; config->entry_timeout=0; config->attr_timeout=0; config->negative_timeout=0;
    return current();
}
static int mount_getattr(const char *path,struct stat *st,struct fuse_file_info *fi) {
    (void)fi; return sm_getattr(current(),path,st);
}
static int mount_open(const char *path,struct fuse_file_info *fi) {
    int r=sm_open_file(current(),path,fi->flags);
    if(!r)fi->direct_io=1;
    return r;
}
static int mount_read(const char *path,char *buffer,size_t size,off_t offset,struct fuse_file_info *fi) {
    (void)fi; return sm_read(current(),path,buffer,size,offset);
}
static int mount_access(const char *path,int mask) {
    struct stat st; int r;
    if(mask&W_OK)return -EROFS;
    r=sm_getattr(current(),path,&st);
    if(!r && (mask&X_OK) && !S_ISDIR(st.st_mode))return -EACCES;
    return r;
}
struct Directory { void *buffer; fuse_fill_dir_t fill; off_t cursor,offset; int full; };
static int directory_item(void *ctx,const char *name,sdfs_size length,const struct SdfsStat *st) {
    struct Directory *d=ctx; (void)st;
    if(length>255)return -ENAMETOOLONG;
    if(d->cursor==INT64_MAX)return -EOVERFLOW;
    ++d->cursor;
    if(d->cursor<=d->offset)return 0;
    if(d->fill(d->buffer,name,NULL,d->cursor,0)) { d->full=1; return SDFS_END; }
    return 0;
}
static int mount_readdir(const char *path,void *buffer,fuse_fill_dir_t fill,off_t offset,
                          struct fuse_file_info *fi,enum fuse_readdir_flags flags) {
    struct Directory d={buffer,fill,0,offset,0}; struct SdfsStat st; int r;
    (void)fi; (void)flags;
    if(offset<0)return -EINVAL;
    r=sdfs_stat(current()->fs,path,&st);
    if(r)return sm_errno(r);
    if(st.type!=SDFS_DIRECTORY)return -ENOTDIR;
    r=directory_item(&d,".",1,&st);
    if(!r)r=directory_item(&d,"..",2,&st);
    if(!r)r=sdfs_list(current()->fs,path,directory_item,&d);
    if(d.full)return 0;
    if(r==-ENAMETOOLONG || r==-EOVERFLOW)return r;
    return sm_errno(r);
}
static int mount_statfs(const char *path,struct statvfs *st) {
    (void)path; return sm_statfs(current(),st);
}
static const struct fuse_operations operations={
    .init=mount_init,.getattr=mount_getattr,.open=mount_open,.read=mount_read,
    .readdir=mount_readdir,.access=mount_access,.statfs=mount_statfs
};
static void usage(const char *program) {
    fprintf(stderr,"Usage: %s [--recover-copy] [--offset BYTES] [--size BYTES] [-f|-d] IMAGE MOUNTPOINT\n"
        "       %s [--recover-copy] [--offset BYTES] [--size BYTES] --check IMAGE\n"
        "Read-only SDFS v1. Regular image files only; never opens block devices.\n"
        "Offsets/sizes are decimal bytes aligned to 512. --size defaults to remainder.\n"
        "--recover-copy replays ONLY in a private unlinked temporary copy ($TMPDIR or /tmp).\n"
        "Encrypted v1/v2 supported. Pending DAK rotation is reported, never advanced automatically.\n"
        "Unlock: SDFS_PASSWORD or SDFS_PASSWORD_FILE, or --password-file PATH; never a password argument.\n"
        "No default password is tried. Public factory passwords are provisioning-only, not confidential storage.\n"
        "-f foreground, -d foreground FUSE debugging. Unmount: fusermount3 -u MOUNTPOINT\n",program,program);
}
static int parse_number(const char *text,uint64_t *value) {
    char *end; unsigned long long parsed;
    if(!text || !*text || *text<'0' || *text>'9')return 0;
    errno=0; parsed=strtoull(text,&end,10);
    if(errno || *end)return 0;
    *value=parsed; return 1;
}
int main(int argc,char **argv) {
    struct SmImage image; uint64_t offset=0,size=0; int recover=0,foreground=0,debug=0,check=0;
    const char *source=NULL,*mountpoint=NULL; int i,r,n=0; char *fargv[12];
    for(i=1;i<argc;i++) {
        if(!strcmp(argv[i],"--help") || !strcmp(argv[i],"-h")) { usage(argv[0]); return 0; }
        if(!strcmp(argv[i],"--recover-copy"))recover=1;
        else if(!strcmp(argv[i],"--check"))check=1;
        else if(!strcmp(argv[i],"-f"))foreground=1;
        else if(!strcmp(argv[i],"-d"))debug=foreground=1;
        else if(!strcmp(argv[i],"--password-file")) {
            if(++i==argc || getenv("SDFS_PASSWORD_FILE") || setenv("SDFS_PASSWORD_FILE",argv[i],1)) {
                usage(argv[0]); return 2;
            }
        }
        else if(!strcmp(argv[i],"--offset") || !strcmp(argv[i],"--size")) {
            int is_offset=!strcmp(argv[i],"--offset");
            if(++i==argc || !parse_number(argv[i],is_offset?&offset:&size)) { usage(argv[0]); return 2; }
        } else if(argv[i][0]=='-' || (source && mountpoint)) { usage(argv[0]); return 2; }
        else if(!source)source=argv[i]; else mountpoint=argv[i];
    }
    if(!source || (check?!!mountpoint:!mountpoint)) { usage(argv[0]); return 2; }
    if(recover)fprintf(stderr,"Creating private recovery copy; source image is opened read-only.\n");
    r=sm_image_open(&image,source,offset,size,recover);
    if(r) {
        fprintf(stderr,"Cannot mount SDFS: %s",strerror(-r));
        if(image.engine_error)fprintf(stderr," (SDFS %d: %s)",image.engine_error,sm_engine_error(image.engine_error));
        fprintf(stderr,"\n"); return 1;
    }
    if(image.encrypted) {
        struct SdfsEncryptedInfo envelope;
        r=sdfs_encrypted_get_info(image.encrypted,&envelope);
        if(r) { sm_image_close(&image); return 1; }
        if(envelope.flags&SDFS_ENCRYPTED_INFO_ROTATING)
            fprintf(stderr,"DAK rotation pending; read-only view uses both keys. "
                    "Resume RESET_DAK explicitly in SDOS; this tool does not advance it.\n");
        if(envelope.flags&SDFS_ENCRYPTED_INFO_REPLAY)
            fprintf(stderr,"Committed encrypted recovery record is exposed as a read-only overlay; "
                    "source unchanged.\n");
    }
    if(check) {
        struct SdfsInfo info;
        r=sdfs_info(image.fs,&info);
        if(!r)printf("SDFS v1 valid; blocks=%" PRIu64 " free=%" PRIu64 " journal=%u compression=%u encryption=%s read-only=yes recovery-copy=%s\n",
                     (uint64_t)info.total_blocks,(uint64_t)info.free_blocks,
                     !!(info.features&SDFS_FEATURE_JOURNAL),info.compression,
                     image.encrypted?"aes256-gcm":"none",recover?"yes":"no");
        sm_image_close(&image); return r?1:0;
    }
    /* No arbitrary FUSE option pass-through: read-only, no execution, and a
       single dispatcher thread are mandatory, not user-overridable defaults. */
    fargv[n++]=argv[0]; fargv[n++]="-s";
    fargv[n++]="-o"; fargv[n++]="ro,nodev,nosuid,noexec,default_permissions,fsname=SDFS,subtype=sdfs";
    if(foreground)fargv[n++]="-f";
    if(debug)fargv[n++]="-d";
    fargv[n++]=(char *)mountpoint; fargv[n]=NULL;
    r=fuse_main(n,fargv,&operations,&image);
    sm_image_close(&image); return r;
}
