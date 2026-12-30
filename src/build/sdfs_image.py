"""Host-side SDFS image builder using the exact freestanding C filesystem engine.

Only the temporary import manifest is encoded here; on-disk SDFS structures
are exclusively read and written by sdfs.c. No physical devices are opened.
"""
import contextlib
import importlib.util
import json
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess
import tempfile
import time
import uuid


HOST_SOURCE = r'''
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "sdfs.h"
#include "sdfs_host.h"

struct Host { int fd; uint64_t base, sectors; };

static int host_transfer(struct Host *host, sdfs_u64 sector, sdfs_u32 count,
                         void *buffer, int writing) {
    uint64_t offset, remaining = (uint64_t)count * SDFS_SECTOR_SIZE;
    unsigned char *cursor = buffer;
    if (sector > host->sectors || count > host->sectors - sector) return SDFS_RANGE;
    if (sector > UINT64_MAX - host->base) return SDFS_RANGE;
    offset = host->base + sector;
    if (offset > INT64_MAX / SDFS_SECTOR_SIZE) return SDFS_RANGE;
    offset *= SDFS_SECTOR_SIZE;
    if (remaining > (uint64_t)INT64_MAX - offset) return SDFS_RANGE;
    while (remaining) {
        size_t length = remaining > 1048576 ? 1048576 : (size_t)remaining;
        ssize_t result = writing ? pwrite(host->fd, cursor, length, (off_t)offset)
                                 : pread(host->fd, cursor, length, (off_t)offset);
        if (result < 0 && errno == EINTR) continue;
        if (result <= 0) return SDFS_IO;
        cursor += result; offset += (uint64_t)result; remaining -= (uint64_t)result;
    }
    return SDFS_OK;
}
static int host_read(void *context, sdfs_u64 sector, sdfs_u32 count, void *out) {
    return host_transfer(context, sector, count, out, 0);
}
static int host_write(void *context, sdfs_u64 sector, sdfs_u32 count, const void *in) {
    return host_transfer(context, sector, count, (void *)in, 1);
}
/* A new image is worth nothing before it is complete, so create_image syncs it once at the end.
   Doing that after every step of the journal takes minutes. */
static int host_flush(void *context) { (void)context; return SDFS_OK; }
static void *host_alloc(void *context, sdfs_size size) { (void)context; return malloc(size); }
static void host_free(void *context, void *pointer) { (void)context; free(pointer); }
static struct SdfsIo host_io(struct Host *host, int read_only) {
    struct SdfsIo io = {0};
    io.context = host; io.sector_count = host->sectors;
    io.flags = read_only ? SDFS_IO_READ_ONLY : 0;
    io.read = host_read; io.write = read_only ? NULL : host_write;
    io.flush = read_only ? NULL : host_flush; io.alloc = host_alloc; io.free = host_free;
    return io;
}
static int parse_u64(const char *text, uint64_t *value) {
    char *end; unsigned long long parsed;
    if (!text[0] || text[0] == '-') return 0;
    errno = 0; parsed = strtoull(text, &end, 10);
    if (errno || *end) return 0;
    *value = parsed; return 1;
}
static int regular_fd(int fd) {
    struct stat status;
    return fstat(fd, &status) == 0 && S_ISREG(status.st_mode);
}
static int open_read(struct Host *host, const char *path, const char *base, const char *sectors) {
    struct stat status, before;
    if (!parse_u64(base, &host->base) || !parse_u64(sectors, &host->sectors) ||
        host->base > INT64_MAX / SDFS_SECTOR_SIZE ||
        host->sectors > INT64_MAX / SDFS_SECTOR_SIZE - host->base) return SDFS_RANGE;
    if (lstat(path, &before) || !S_ISREG(before.st_mode)) return SDFS_INVALID;
    host->fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (host->fd < 0) return SDFS_IO;
    if (fstat(host->fd, &status) != 0 || !S_ISREG(status.st_mode) ||
        status.st_dev != before.st_dev || status.st_ino != before.st_ino ||
        (uint64_t)status.st_size < (host->base + host->sectors) * SDFS_SECTOR_SIZE) {
        close(host->fd); host->fd = -1; return SDFS_INVALID;
    }
    return SDFS_OK;
}
static int read_exact(FILE *input, void *out, size_t length) {
    return !length || fread(out, 1, length, input) == length;
}
static unsigned char *read_blob(FILE *input, size_t *length) {
    unsigned char word[4], *bytes;
    uint32_t size;
    if (!read_exact(input, word, 4)) return NULL;
    size = (uint32_t)word[0] | (uint32_t)word[1] << 8 |
           (uint32_t)word[2] << 16 | (uint32_t)word[3] << 24;
    if ((uint64_t)size + 1 > SIZE_MAX) return NULL;
    bytes = malloc((size_t)size + 1);
    if (!bytes) return NULL;
    if (!read_exact(input, bytes, size)) { free(bytes); return NULL; }
    bytes[size] = 0; *length = size; return bytes;
}
static char *read_string(FILE *input) {
    size_t size; unsigned char *value = read_blob(input, &size);
    if (value && memchr(value, 0, size)) { free(value); return NULL; }
    return (char *)value;
}
static int copy_source(struct Sdfs *fs, const char *path, const char *source) {
    unsigned char buffer[65536];
    struct stat before, after;
    int result, input = open(source, O_RDONLY | O_NOFOLLOW);
    sdfs_u64 offset = 0;
    if (input < 0) return SDFS_IO;
    if (fstat(input, &before) || !S_ISREG(before.st_mode)) { close(input); return SDFS_INVALID; }
    result = sdfs_create(fs, path);
    while (result == SDFS_OK) {
        ssize_t count = read(input, buffer, sizeof(buffer));
        sdfs_size written = 0;
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) { result = SDFS_IO; break; }
        if (!count) break;
        result = sdfs_write(fs, path, offset, buffer, (size_t)count, &written);
        if (result == SDFS_OK && written != (size_t)count) result = SDFS_IO;
        offset += written;
    }
    if (result == SDFS_OK && (fstat(input, &after) || before.st_size != after.st_size ||
        before.st_mtim.tv_sec != after.st_mtim.tv_sec || before.st_mtim.tv_nsec != after.st_mtim.tv_nsec ||
        offset != (sdfs_u64)before.st_size)) result = SDFS_IO;
    close(input); return result;
}
static int import_manifest(struct Sdfs *fs, const char *path) {
    FILE *input = fopen(path, "rb");
    unsigned char magic[8];
    int command, result = SDFS_OK;
    if (!input) return SDFS_IO;
    if (!read_exact(input, magic, 8) || memcmp(magic, "SDFSMAN1", 8)) {
        fclose(input); return SDFS_INVALID;
    }
    while ((command = fgetc(input)) > 0) {
        char *destination = read_string(input), *other = NULL;
        unsigned char *value = NULL; size_t length = 0;
        if (!destination) { result = SDFS_INVALID; break; }
        if (command == 1) result = sdfs_mkdir(fs, destination);
        else if (command == 2) {
            other = read_string(input);
            result = other ? copy_source(fs, destination, other) : SDFS_INVALID;
        } else if (command == 3) {
            other = read_string(input); value = read_blob(input, &length);
            result = other && value ? sdfs_setattr(fs, destination, other, value, length) : SDFS_INVALID;
        } else result = SDFS_INVALID;
        if (result != SDFS_OK) fprintf(stderr, "SDFS import failed for %s (code %d)\n", destination, result);
        free(destination); free(other); free(value);
        if (result != SDFS_OK) break;
        printf("%c\n", command == 1 ? 'D' : command == 2 ? 'F' : 'A'); fflush(stdout);
    }
    if (result == SDFS_OK && (command != 0 || fgetc(input) != EOF || ferror(input))) result = SDFS_INVALID;
    fclose(input); return result;
}
static int create_image(int argc, char **argv) {
    struct Host host = {-1, 0, 0};
    struct SdfsIo io;
    struct SdfsFormat format = {0};
    struct Sdfs *fs = NULL;
    struct SdfsEncrypted *encrypted = NULL;
    struct SdfsEncryptedHooks hooks = {sdfs_host_random, NULL, NULL, NULL};
    unsigned char password[SDFS_CRYPTO_PASSWORD_MAX + 3] = {0};
    size_t password_length = 0;
    int result = SDFS_INVALID;
    unsigned index;
    if (argc != 10 || !parse_u64(argv[3], &host.sectors) ||
        !host.sectors || host.sectors > INT64_MAX / SDFS_SECTOR_SIZE ||
        (strcmp(argv[5], "0") && strcmp(argv[5], "1")) || strlen(argv[6]) != 32) return result;
    format.features = argv[5][0] == '1' ? SDFS_FEATURE_JOURNAL : 0;
    if (!strcmp(argv[8], "none")) format.compression = SDFS_COMPRESSION_NONE;
    else if (!strcmp(argv[8], "rle")) format.compression = SDFS_COMPRESSION_RLE;
    else return SDFS_INVALID;
    if (strcmp(argv[9], "none") && strcmp(argv[9], "aes256-gcm")) return SDFS_INVALID;
    format.label = argv[4];
    for (index = 0; index < 16; ++index) {
        unsigned byte;
        if (sscanf(argv[6] + index * 2, "%2x", &byte) != 1) return SDFS_INVALID;
        format.uuid[index] = (unsigned char)byte;
    }
    host.fd = open(argv[2], O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (host.fd < 0) return SDFS_IO;
    if (!regular_fd(host.fd) || ftruncate(host.fd, (off_t)(host.sectors * SDFS_SECTOR_SIZE))) goto done;
    puts("B"); fflush(stdout);
    io = host_io(&host, 0);
    if (!strcmp(argv[9], "aes256-gcm")) {
        struct SdfsEncryptedFormat envelope = {0};
        memcpy(envelope.uuid, format.uuid, sizeof(envelope.uuid));
        envelope.label = format.label;
        result = sdfs_host_password(password, &password_length, 1);
        if (result == SDFS_OK)
            result = sdfs_encrypted_format(&io, &envelope, password, password_length, &hooks, &encrypted);
        sdfs_crypto_wipe(password, sizeof(password));
        if (result != SDFS_OK) goto done;
        io = *sdfs_encrypted_io(encrypted);
    }
    result = sdfs_format(&io, &format);
    if (result != SDFS_OK) goto done;
    puts("R"); fflush(stdout);
    result = sdfs_mount(&io, &fs);
    if (result != SDFS_OK) goto done;
    result = sdfs_host_check_identity(fs, encrypted);
    if (result != SDFS_OK) goto done;
    result = import_manifest(fs, argv[7]);
    if (result == SDFS_OK) result = sdfs_sync(fs);
    if (result == SDFS_OK && fsync(host.fd)) result = SDFS_IO;
done:
    if (fs) sdfs_unmount(fs);
    sdfs_encrypted_close(encrypted);
    sdfs_crypto_wipe(password, sizeof(password));
    if (close(host.fd) && result == SDFS_OK) result = SDFS_IO;
    return result;
}
static void json_string(const char *text) {
    const unsigned char *p = (const unsigned char *)text;
    putchar('"');
    for (; *p; ++p) {
        if (*p == '"' || *p == '\\') printf("\\%c", *p);
        else if (*p < 32) printf("\\u%04x", *p);
        else putchar(*p);
    }
    putchar('"');
}
struct HostDirectory { struct HostDirectory *next; char path[]; };
struct HostInventory { const char *parent; struct HostDirectory *pending; };
static int inventory_item(void *context, const char *name, sdfs_size length,
                          const struct SdfsStat *value) {
    struct HostInventory *walk = context;
    struct HostDirectory *item;
    size_t parent_length = strlen(walk->parent);
    if (parent_length == 1) parent_length = 0;
    if (length > SIZE_MAX - sizeof(*item) - parent_length - 2) return SDFS_RANGE;
    item = malloc(sizeof(*item) + parent_length + length + 2);
    if (!item) return SDFS_NO_MEMORY;
    memcpy(item->path, walk->parent, parent_length);
    item->path[parent_length] = '/';
    memcpy(item->path + parent_length + 1, name, length);
    item->path[parent_length + length + 1] = 0;
    printf("{\"path\":"); json_string(item->path);
    printf(",\"size\":%llu,\"type\":%u}\n", value->size, value->type);
    if (value->type == SDFS_DIRECTORY) {
        item->next = walk->pending; walk->pending = item;
    } else free(item);
    return ferror(stdout) ? SDFS_IO : SDFS_OK;
}
static int inventory_image(struct Sdfs *fs) {
    struct HostInventory walk = {"/", NULL};
    int result = sdfs_list(fs, "/", inventory_item, &walk);
    while (walk.pending) {
        struct HostDirectory *item = walk.pending;
        walk.pending = item->next; walk.parent = item->path;
        if (!result) result = sdfs_list(fs, item->path, inventory_item, &walk);
        free(item);
    }
    return result;
}
static int inspect_image(int argc, char **argv) {
    struct Host host = {-1, 0, 0}; struct SdfsIo io; struct Sdfs *fs = NULL;
    struct SdfsEncrypted *encrypted = NULL;
    struct SdfsEncryptedInfo envelope;
    unsigned char password[SDFS_CRYPTO_PASSWORD_MAX + 3] = {0};
    size_t password_length = 0;
    int result;
    if (argc < 5) return SDFS_INVALID;
    result = open_read(&host, argv[2], argv[3], argv[4]);
    if (result != SDFS_OK) return result;
    io = host_io(&host, 1);
    result = sdfs_encrypted_probe(&io, &envelope);
    if (result == SDFS_OK) {
        result = sdfs_host_password(password, &password_length, 1);
        if (result == SDFS_OK)
            result = sdfs_encrypted_open(&io, password, password_length, NULL, &encrypted);
        sdfs_crypto_wipe(password, sizeof(password));
        if (result != SDFS_OK) goto done;
        io = *sdfs_encrypted_io(encrypted);
    } else if (result != SDFS_NOT_FOUND) goto done;
    result = sdfs_mount(&io, &fs);
    if (result != SDFS_OK) goto done;
    result = sdfs_host_check_identity(fs, encrypted);
    if (result != SDFS_OK) goto done;
    if (!strcmp(argv[1], "info") && argc == 5) {
        struct SdfsInfo value;
        result = sdfs_info(fs, &value);
        if (result == SDFS_OK && encrypted)
            result = sdfs_encrypted_get_info(encrypted, &envelope);
        if (result == SDFS_OK) {
            printf("{\"label\":"); json_string(value.label);
            printf(",\"features\":%u,\"compression\":%u,\"encryption\":%u,"
                   "\"total_blocks\":%llu,\"free_blocks\":%llu,\"allocated_blocks\":%llu,"
                   "\"physical_sectors\":%llu,\"logical_sectors\":%llu,\"envelope_version\":%u}\n",
                   value.features, value.compression, encrypted ? 1U : value.encryption,
                   value.total_blocks, value.free_blocks, value.total_blocks - value.free_blocks,
                   (unsigned long long)host.sectors, io.sector_count, encrypted ? envelope.version : 0U);
        }
    } else if (!strcmp(argv[1], "inventory") && argc == 5) {
        result = inventory_image(fs);
    } else if (!strcmp(argv[1], "stat") && argc == 6) {
        struct SdfsStat value;
        result = sdfs_stat(fs, argv[5], &value);
        if (result == SDFS_OK) printf("{\"id\":%llu,\"size\":%llu,\"type\":%u}\n",
                                     value.id, value.size, value.type);
    } else if (!strcmp(argv[1], "read") && argc == 6) {
        unsigned char bytes[65536]; sdfs_u64 offset = 0;
        do {
            sdfs_size count = 0;
            result = sdfs_read(fs, argv[5], offset, bytes, sizeof(bytes), &count);
            if (result != SDFS_OK || !count) break;
            if (fwrite(bytes, 1, count, stdout) != count) { result = SDFS_IO; break; }
            offset += count;
        } while (result == SDFS_OK);
    } else if (!strcmp(argv[1], "attr") && argc == 7) {
        unsigned char *bytes = NULL; sdfs_u64 length = 0;
        result = sdfs_getattr(fs, argv[5], argv[6], NULL, 0, &length);
        if ((result == SDFS_OK || result == SDFS_BUFFER_SMALL) && length <= SIZE_MAX) {
            bytes = malloc(length ? (size_t)length : 1);
            if (!bytes) result = SDFS_NO_MEMORY;
            else {
                result = sdfs_getattr(fs, argv[5], argv[6], bytes, (size_t)length, &length);
                if (result == SDFS_OK && fwrite(bytes, 1, (size_t)length, stdout) != length) result = SDFS_IO;
                free(bytes);
            }
        }
    } else result = SDFS_INVALID;
done:
    if (fs) sdfs_unmount(fs);
    sdfs_encrypted_close(encrypted);
    sdfs_crypto_wipe(password, sizeof(password));
    close(host.fd); return result;
}
int main(int argc, char **argv) {
    int result = argc > 1 && !strcmp(argv[1], "create") ? create_image(argc, argv) : inspect_image(argc, argv);
    if (result != SDFS_OK) {
        fprintf(stderr, "SDFS host operation failed (code %d)\n", result); return 1;
    }
    if (fflush(stdout) != 0) return 1;
    return 0;
}
'''


def source_paths():
    source = Path(os.environ.get('SDOS_SOURCE_ROOT', Path(__file__).resolve().parents[1]))
    return source / 'kernel/core/sdfs/sdfs.c', source / 'kernel/core/sdfs/sdfs.h'


def host_build_inputs():
    engine, header = source_paths()
    project = Path(os.environ.get('SDOS_PROJECT_ROOT', Path(__file__).resolve().parents[2]))
    vendor = project / 'vendor/bearssl'
    specification = importlib.util.spec_from_file_location('sdfs_bearssl', vendor / 'build/sdfs.py')
    if specification is None or specification.loader is None:
        raise ValueError('Missing BearSSL SDFS build configuration')
    module = importlib.util.module_from_spec(specification)
    try:
        specification.loader.exec_module(module)
    except OSError as error:
        raise ValueError('Missing BearSSL SDFS build configuration') from error
    sources = [engine, header.parent / 'encrypted_io.c', header.parent / 'encrypted_io_v2.c',
               header.parent / 'crypto.c',
               *(vendor / 'src' / name for name in module.SOURCES)]
    includes = [header.parent, engine.parents[3] / 'build', vendor / 'inc', vendor / 'src']
    dependencies = [*sources, *header.parent.glob('*.h'), includes[1] / 'sdfs_host.h',
                    vendor / 'build/sdfs.py', *vendor.glob('inc/*.h'),
                    vendor / 'src/inner.h', vendor / 'src/config.h']
    return sources, includes, dependencies


def compile_host(output, sources, *, flags=(), include_engine=True):
    compiler = validate_host_tools()
    shared, includes, _ = host_build_inputs()
    if not include_engine:
        shared = shared[1:]
    result = subprocess.run([*compiler, '-std=c11', '-O2', '-Wall', '-Wextra',
                             '-D_FILE_OFFSET_BITS=64', '-D_POSIX_C_SOURCE=200809L',
                             *(flag for path in includes for flag in ('-I', str(path))),
                             *map(str, sources), *map(str, shared), *flags, '-o', str(output)],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if result.returncode:
        raise ValueError('Could not build shared SDFS host tool:\n' + result.stderr[-16384:])


def validate_host_tools():
    compiler = shlex.split(os.environ.get('HOST_CC', 'cc'))
    if not compiler or shutil.which(compiler[0]) is None:
        raise ValueError('SDFS packaging requires a native C compiler (HOST_CC, default cc)')
    for path in host_build_inputs()[2]:
        if not path.is_file():
            raise ValueError('Missing shared SDFS/crypto build dependency: ' + str(path))
    return compiler


@contextlib.contextmanager
def host_tool(directory):
    validate_host_tools()
    with tempfile.TemporaryDirectory(prefix='.sdfs-host-', dir=directory) as name:
        root = Path(name)
        source = root / 'host.c'
        source.write_text(HOST_SOURCE, encoding='utf-8')
        output = root / 'sdfs-host'
        compile_host(output, [source])
        yield output


def blob(output, value):
    if isinstance(value, str):
        value = value.encode('utf-8')
    if len(value) > 0xffffffff:
        raise ValueError('SDFS import-manifest field exceeds host length limit')
    output.write(struct.pack('<I', len(value)))
    output.write(value)


def timestamp(nanoseconds):
    seconds, fraction = divmod(nanoseconds, 1_000_000_000)
    civil = time.localtime(seconds)
    if not 1 <= civil.tm_year <= 65535:
        raise ValueError('Staged timestamp is outside the SDOS civil-time range')
    return struct.pack('<H6B', civil.tm_year, civil.tm_mon, civil.tm_mday, civil.tm_hour,
                       civil.tm_min, civil.tm_sec, fraction // 10_000_000)


def manifest(path, volume, attributes=None):
    directories = sorted(filter(None, volume.directories.values()), key=lambda p: (p.count('/'), p))
    files = sorted(volume.files.values())
    with path.open('xb') as output:
        output.write(b'SDFSMAN1')
        for directory in directories:
            output.write(b'\x01')
            blob(output, '/' + directory)
        for target, source in files:
            output.write(b'\x02')
            blob(output, '/' + target)
            blob(output, os.fsencode(source.resolve()))
            status = source.stat()
            times = {'mtime': status.st_mtime_ns, 'atime': status.st_atime_ns}
            if hasattr(status, 'st_birthtime_ns'):
                times['ctime'] = status.st_birthtime_ns
            for name, value in times.items():
                output.write(b'\x03')
                blob(output, '/' + target)
                blob(output, name)
                blob(output, timestamp(value))
        for target, fields in (attributes or {}).items():
            for name, value in fields.items():
                if not target.startswith('/') or '\0' in target or not name or '\0' in name:
                    raise ValueError('Invalid SDFS import attribute path or name')
                output.write(b'\x03')
                blob(output, target)
                blob(output, name)
                blob(output, value)
        output.write(b'\0')
    return len(directories), len(files)


def validate_options(compression, encryption):
    if compression not in ('none', 'rle'):
        raise ValueError('SDFS_COMPRESSION must be none or rle')
    if encryption not in ('none', 'aes256-gcm'):
        raise ValueError('SDFS_ENCRYPTION must be none or aes256-gcm')


def validate_password(environment=None, *, bootable=False):
    """Validate input without logging it; optionally enforce the SDOS boot prompt limits."""
    environment = os.environ if environment is None else environment
    value, path = environment.get('SDFS_PASSWORD'), environment.get('SDFS_PASSWORD_FILE')
    if value is not None and path is not None:
        raise ValueError('Set only one of SDFS_PASSWORD and SDFS_PASSWORD_FILE')
    if path is not None:
        import stat
        try:
            if not stat.S_ISREG(os.lstat(path).st_mode):
                raise ValueError('SDFS_PASSWORD_FILE must be a regular non-symlink file')
            fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
            with os.fdopen(fd, 'rb') as source:
                if not stat.S_ISREG(os.fstat(source.fileno()).st_mode):
                    raise ValueError('SDFS_PASSWORD_FILE must be a regular file')
                value = source.read(1027)
            if value.endswith(b'\n'):
                value = value[:-1]
                if value.endswith(b'\r'):
                    value = value[:-1]
        except OSError as error:
            raise ValueError('Cannot read SDFS_PASSWORD_FILE') from error
    elif value is not None:
        value = os.fsencode(value)
    if value is not None and (not 1 <= len(value) <= 1024):
        raise ValueError('SDFS password must contain 1..1024 bytes')
    if bootable and value is not None and (
            not 8 <= len(value) <= 127 or any(byte < 0x20 or byte > 0x7e for byte in value)):
        raise ValueError('Bootable SDOS SDFS passwords must contain 8..127 printable ASCII characters')
    return value is None or value == b'KRNL_DEFAULTPASS'


def create(tool, image, volume, sectors, label, journal, progress, attributes=None,
           *, compression='none', encryption='none'):
    validate_options(compression, encryption)
    if encryption != 'none' and validate_password():
        print('WARNING: PUBLIC PROVISIONING KEY: this encrypted factory image is NOT confidential. '
              'Holders of the original image can decrypt later data even after password rekey. '
              'Clones share its data key until an explicit, completed RESET_DAK. '
              'For confidentiality, format a fresh image with a private SDFS_PASSWORD_FILE.',
              file=__import__('sys').stderr)
    if type(journal) is not bool:
        raise ValueError('SDFS journal setting must be a boolean')
    if type(sectors) is not int or sectors <= 0 or sectors > (2**63 - 1) // 512:
        raise ValueError('SDFS image sector count is outside the host file range')
    if image.exists() or image.is_symlink():
        raise ValueError('SDFS image destination must not already exist')
    plan = image.with_name(image.name + '.manifest')
    directories, files = manifest(plan, volume, attributes)
    counts = {'D': 0, 'F': 0}
    progress(label + ' allocation', 0, 1)
    try:
        with tempfile.TemporaryFile() as errors:
            process = subprocess.Popen([str(tool), 'create', str(image), str(sectors), label,
                                        str(int(journal)), uuid.uuid4().hex, str(plan), compression, encryption],
                                       stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=errors,
                                       text=True)
            try:
                for event in process.stdout:
                    event = event.strip()
                    if event == 'B':
                        progress(label + ' allocation', 1, 1)
                        progress(label + ' SDFS format', 0, 1)
                    elif event == 'R':
                        progress(label + ' SDFS format', 1, 1)
                        progress(label + ' directories', 0 if directories else 1, directories or 1)
                    elif event in counts:
                        if event == 'F' and not counts['F']:
                            progress(label + ' files', 0, files)
                        counts[event] += 1
                        progress(label + (' directories' if event == 'D' else ' files'), counts[event],
                                 directories if event == 'D' else files)
                    elif event != 'A':
                        raise ValueError('Unexpected response from SDFS formatter: ' + event)
                if process.wait():
                    errors.seek(0, os.SEEK_END)
                    errors.seek(max(0, errors.tell() - 16384))
                    raise ValueError('SDFS image creation failed:\n' + errors.read().decode('utf-8', 'replace'))
            finally:
                if process.poll() is None:
                    process.terminate()
                    process.wait()
                process.stdout.close()
        if counts != {'D': directories, 'F': files} or image.stat().st_size != sectors * 512:
            raise ValueError('SDFS formatter did not populate the complete planned image')
        if not files:
            progress(label + ' files', 1, 1)
    finally:
        plan.unlink(missing_ok=True)


def inspect(tool, command, image, start, sectors, *arguments):
    result = subprocess.run([str(tool), command, str(image), str(start), str(sectors), *arguments],
                            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if result.returncode:
        raise ValueError('SDFS verification failed: ' + result.stderr.decode('utf-8', 'replace'))
    return result.stdout


def populate(image, volume, sectors, label, journal, progress, *, compression='none', encryption='none'):
    with host_tool(image.parent) as tool:
        create(tool, image, volume, sectors, label, journal, progress,
               compression=compression, encryption=encryption)
        # A fresh read-only mount checks the actual serialized filesystem.
        info = json.loads(inspect(tool, 'info', image, 0, sectors))
        if (info['features'] != int(journal) or info['compression'] != int(compression == 'rle') or
                info['encryption'] != int(encryption == 'aes256-gcm')):
            raise ValueError('SDFS serialized options differ from requested configuration')
