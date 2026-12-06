#ifndef SDOS_CLIPBOARD_API_H
#define SDOS_CLIPBOARD_API_H
#include "user_api.h"

/* Typed desktop_control operations. No KernelApi layout change. */
#define DESK_CLIPBOARD_SET 32U
#define DESK_CLIPBOARD_GET 33U
#define DESK_CLIPBOARD_CLEAR 34U
#define CLIPBOARD_EMPTY 0U
#define CLIPBOARD_TEXT 1U
#define CLIPBOARD_FILE 2U
#define CLIPBOARD_FILES 3U
#define CLIPBOARD_CAPACITY 1024U
#define CLIPBOARD_PATH_CAPACITY 512U
#define CLIPBOARD_OK 0
#define CLIPBOARD_INVALID -1
#define CLIPBOARD_DENIED -2
#define CLIPBOARD_FULL -3
/* length excludes the required NUL. FILE contains one absolute path, not
   file contents. SET canonicalizes it. GET always returns a zero-filled tail.
   Storage is kernel-owned, per UID, and survives the copying process's exit.
   CLEAR takes NULL,0. GET/SET take exactly sizeof(struct ClipboardData).
   Text is uninterpreted UTF-8 bytes without embedded NULs. A file reference
   grants no access: readers must use their ordinary permission-checked FS API. */
struct ClipboardData {u32 format,length;char data[CLIPBOARD_CAPACITY];};
/* FILES is a packed list of NUL-terminated absolute paths. length includes
   every path terminator; data[length] is an additional zero. No truncation.
   FILE remains the original single-path ABI (length excludes its terminator).
   Too many/long references return FULL without changing the old clipboard. */

#endif
