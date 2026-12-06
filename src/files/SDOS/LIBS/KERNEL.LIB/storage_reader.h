#ifndef SDOS_STORAGE_READER_H
#define SDOS_STORAGE_READER_H
#include "storage_api.h"
#define STORAGE_READER 24U
#define RTSX_INFO_VERSION 1U
#define RTSX_INFO_V1_SIZE 64U
#define RTSX_INFO_RESPONSE_SIZE 76U
#define RTSX_INFO_READY 1U
#define RTSX_INFO_USED 2U
#define RTSX_INFO_REBOOT_REQUIRED 4U
#define RTSX_INFO_READ_ONLY 8U
#define RTSX_INFO_BLOCK_ADDRESSING 16U
#define RTSX_INFO_LOCK_SWITCH 32U
#define RTSX_INFO_CSD_PERMANENT 64U
#define RTSX_INFO_CSD_TEMPORARY 128U
#define RTSX_INFO_NO_WRITE_CLASS 256U
#define RTSX_STAGE_NONE 0U
#define RTSX_STAGE_CLEAR 1U
#define RTSX_STAGE_CHIP 2U
#define RTSX_STAGE_DETECT 3U
#define RTSX_STAGE_SETTLE 4U
#define RTSX_STAGE_IDENTITY 5U
#define RTSX_STAGE_POWER 6U
#define RTSX_STAGE_COMMAND 7U
#define RTSX_STAGE_CAPACITY 8U
#define RTSX_STAGE_CLOCK 9U
#define RTSX_STAGE_VERIFY 10U
#define RTSX_STAGE_READY 11U
/* Cached only. Existing 64-byte and response-extension callers remain valid.
   init_* records the latest explicit initialization attempt, not later polling.
   command is meaningful only at COMMAND stage. No kernel pointers are exposed. */
struct RtsxInfo {
    unsigned int size, version, location, flags;
    int last_error;
    unsigned int rca;
    unsigned long long sectors;
    unsigned char cid[16], csd[16];
    unsigned int response_requested, response_required;
    int response_actual;
    unsigned int response_reserved; /* Preserve the old x64 tail padding. */
    unsigned int init_stage, init_command;
    int init_error;
    unsigned int init_response_requested, init_response_required;
    int init_response_actual;
};
/* index is the disk registry ordinal (not a reader ordinal). END means no more
   disks; UNSUPPORTED means this disk has no cached reader export. No media
   check, rescan, library open, USB I/O, reset or quarantine change is allowed.
   Separate request leaves StorageRequest and KernelApi layouts unchanged. */
struct StorageReaderRequest {
    unsigned int size, index, disk_id, bus, location;
    char driver[32];
    struct RtsxInfo info;
};
#endif
