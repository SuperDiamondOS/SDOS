#ifndef USER_API_H
#define USER_API_H
#include "keyboard_event.h"
#include "app_cpu.h"
#include "users_api.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
#ifdef SDOS_X86_64
typedef unsigned long usize;
#else
typedef unsigned int usize;
#endif

#define FS_MOUNT_PATH_MAX 32
#define FS_PART_UUID_MAX 16
#define FS_DISK_NAME_MAX 24
#define FS_NAME_MAX 256
#define FS_IO_MAX 65536
#define SDOS_CWD_MAX 256
#define GPU_NAME_MAX 24
#define GPU_DRIVER_PATH_MAX 96
#define PROC_PATH_MAX 96
#define PROC_ARGS_MAX 1024

#define PROC_STATE_READY 1
#define PROC_STATE_RUNNING 2
#define PROC_STATE_EXITED 3

#define KEY_UP 1
#define KEY_DOWN 2
#define KEY_LEFT 3
#define KEY_RIGHT 4

#define NET_PING_OK 0
#define NET_PING_TIMEOUT -1
#define NET_PING_RESOLVE_FAILED -2
#define NET_PING_NO_NIC -3

#define MOUSE_BTN_LEFT 0x01
#define MOUSE_BTN_RIGHT 0x02
#define MOUSE_BTN_MIDDLE 0x04

#define VIDEO_MODE_TEXT 0
#define VIDEO_MODE_GFX_320X200X256 1
#define VIDEO_BACKEND_VGA 0
#define VIDEO_BACKEND_BGA 1
#define VIDEO_BACKEND_VGA640 2
#define VIDEO_BACKEND_FRAMEBUFFER 3

#define FONT_KIND_TEXT 0
#define FONT_KIND_GUI 1
#define FONT_TEXT_BYTES 8192U
#define FONT_GUI_BYTES 2048U

/* desktop_start controls; requesting text mode closes the desktop gracefully. */
#define DESKTOP_STOP 0
#define DESKTOP_START 1
#define DESKTOP_EXIT_PENDING 2
#define DESKTOP_STATUS 3
/* CONNECT returns 1 while WM.BIN starts, 0 when connected, -1 on failure. */
#define DESKTOP_CONNECT 4
/* DISCONNECT releases this client. WM persists until REQUEST_TEXT or REQUEST_LOGIN. */
#define DESKTOP_DISCONNECT 5
#define DESKTOP_CLIENTS 6
#define DESKTOP_SHELL 7
#define DESKTOP_SHELL_STATUS 8
#define DESKTOP_WINDOW_COUNT 9
#define DESKTOP_WINDOW_TASK_BASE 0x1000
#define DESKTOP_FOCUS_TASK_BASE 0x2000
#define DESKTOP_WINDOW_PID_BASE 0x3000
#define DESKTOP_FOCUSED_TASK 10
#define DESKTOP_REQUEST_TEXT -1
/* The same, but a session that began at the graphical login ends too, instead of
   going on in a terminal: DESKTOP_EXIT_PENDING returns DESKTOP_EXIT_LOGIN. */
#define DESKTOP_REQUEST_LOGIN -2
#define DESKTOP_EXIT_LOGIN 2

struct FsMountInfo {
    char mount_path[FS_MOUNT_PATH_MAX];
    char part_uuid[FS_PART_UUID_MAX];
    char disk_name[FS_DISK_NAME_MAX];
    u32 disk_id;
    u32 volume_id;
    u32 partition_start_lba;
};

struct FsDirEntry {
    char name[FS_NAME_MAX];
    u8 is_directory;
    u32 size;
};

/* Allocator statistics, not total physical RAM or per-process RSS. Byte counts
   include alignment; heap_total = heap_used + heap_free + heap_metadata. */
struct SystemUsage {
    usize heap_total, heap_used, heap_free, heap_metadata, heap_largest_free;
    u32 allocations, process_count, process_capacity;
    u32 uptime_ms, scheduler_ticks, preemptions;
    /* Since SDOS has several processors; older kernels leave it alone (make it 0 before the call). */
    u32 processors;
};

/* Tick samples, not cycle-accurate time: CPU includes kernel work on the task.
   Subtract unsigned counters from two snapshots with matching pid/generation.
   Heap counts live public mem_alloc/realloc payload capacity (alignment included),
   excluding allocator metadata, library images and kernel/shared allocations. Stack and image
   reservations are separate, non-overlapping capacities, NOT RSS or stack use.
   i686 image backing is a fixed private slot; ELF targets use heap backing. */
struct ProcessUsage {
    int pid;
    u32 generation, cpu_ticks, scheduler_ticks, ticks_per_second;
    usize heap_owned_bytes, stack_reserved_bytes, image_reserved_bytes;
    u32 heap_allocations;
};

struct ProcessInfo {
    int pid;
    int ppid;
    int state;
    int exit_code;
    int is_background;
    char path[PROC_PATH_MAX];
    char args[PROC_ARGS_MAX];
};

struct RtcDateTime {
    u8 year;
    u8 month;
    u8 day;
    u8 hour;
    u8 minute;
    u8 second;
};

struct NetInfo {
    int available;
    u8 mac[6];
    u32 rx_packets;
    u32 tx_packets;
};

struct NetDebugInfo {
    int available;
    u16 io_base;
    u16 isr;
    u8 cr;
    u16 capr;
    u32 rx_offset;
    u16 last_rx_status;
    u16 last_rx_length;
    u32 rx_errors;
    u32 rx_overflows;
    u32 mmio_base;
    u32 link_mbps;
    u8 ip[4], subnet[4], gateway[4], dns[4];
    char driver[16];
    char device_status[80];
    u32 ipv4_configuration; /* 0: none, 1: static, 2: DHCP lease */
    u32 dhcp_state; /* 0: idle, 1: discovery, 2: requesting, 3: bound */
};

struct MouseState {
    int x;
    int y;
    int dx;
    int dy;
    u8 buttons;
};

struct GpuInfo {
    char name[GPU_NAME_MAX];
    char driver_path[GPU_DRIVER_PATH_MAX];
    int active;
    int available;
    int is_builtin;
};

struct DisplayAdapterInfo {
    char name[GPU_NAME_MAX];
    char driver_path[GPU_DRIVER_PATH_MAX];
    int active;
    int available;
    int is_builtin;
};

struct AudioInfo {
    char name[GPU_NAME_MAX];
    char driver_path[GPU_DRIVER_PATH_MAX];
    int active;
    int available;
    int is_builtin;
    u32 sample_rate;
    u8 channels;
    u8 bits_per_sample;
};

struct VideoInfo {
    int mode;
    int width;
    int height;
    int bpp;
    int backend;
};

struct GuiSurface { u8* back; u8* front; int width,height; };

#ifndef SDOS_TEXTDISP_INFO_DEFINED
#define SDOS_TEXTDISP_INFO_DEFINED
struct TextDisplayInfo {char name[32];int available,active;};
#endif
/* Entry point of a thread started with KernelApi.thread_create. */
typedef void (*sdos_thread_entry_t)(void* arg);
/* A CPU fault of an x86_64 ring 3 program, as thread_set_fault_handler gets it:
   regs is R15..R8, RBP, RDI, RSI, RDX, RCX, RBX, RAX. address: page faults only. */
struct CpuFault {
    usize regs[15], vector, error, ip, cs, flags, sp, ss, address;
};
typedef void (*sdos_fault_handler_t)(struct CpuFault* fault);
typedef void (*sdos_syscall_handler_t)(void);
/* mem_protect modes. */
#define MEM_PROTECT_NONE 0U      /* normal memory again */
#define MEM_PROTECT_FAULT 1U     /* any access is a page fault */
#define MEM_PROTECT_SUSPEND 2U   /* all of this program's blocked pages: usable for now */
#define MEM_PROTECT_RESUME 3U    /* ... and blocked again (address and size: 0) */
#define MEM_PROTECT_DEVICE 4U    /* memory of a device, whole 2 MiB (i686: 4 MiB) pages: quick to write in
                                    order (write combining), until the next start. For drivers. */

/* power_semireboot: also start a kernel whose /SDOS/MODULES are of another build. */
#define SEMIREBOOT_ANY_BUILD 1U
struct KernelApi {
    void (*print)(const char* s);
    void (*clear)(void);
    void (*put_char)(char c);
    char (*read_char)(void);
    char (*read_char_nonblock)(void);
    void (*set_color)(u8 color);
    u8 (*get_color)(void);
    void (*power_shutdown)(void);
    void (*power_reboot)(void);
    void (*power_suspend)(void);
    void (*power_hibernate)(void);
    int (*fs_read_file)(const char* path, void* data, usize max_size, usize* out_size);
    int (*fs_write_file)(const char* path, const void* data, usize size);
    int (*fs_append_file)(const char* path, const void* data, usize size);
    int (*fs_delete_file)(const char* path);
    int (*fs_mkdir)(const char* path);
    int (*fs_rmdir)(const char* path);
    int (*fs_rename)(const char* old_path, const char* new_path);
    int (*fs_is_dir)(const char* path);
    int (*fs_is_file)(const char* path);
    usize (*fs_get_mount_count)(void);
    int (*fs_get_mount_info)(usize index, struct FsMountInfo* out_info);
    int (*fs_list_dir)(const char* path, usize index, struct FsDirEntry* out_entry);
    int (*run_bin)(const char* path);
    int (*run_bin_with_args)(const char* path, const char* args);
    const char* (*get_command_line)(void);
    int (*proc_spawn)(const char* path, const char* args, int background);
    int (*proc_kill)(int pid);
    int (*proc_list)(usize index, struct ProcessInfo* out_info);
    int (*proc_getpid)(void);
    int (*lib_open)(const char* path);
    void* (*lib_get_export)(int handle, const char* name);
    int (*lib_close)(int handle);
    int (*rtc_get_time)(struct RtcDateTime* out_time);
    int (*rtc_set_time)(const struct RtcDateTime* in_time);
    int (*net_get_info)(struct NetInfo* out_info);
    int (*net_send_test)(void);
    void (*net_poll)(void);
    int (*net_resolve_host)(const char* host, u8 out_ip[4]);
    int (*net_ping_host)(const char* host, u32 timeout_ms, u32* out_rtt_ms, u8 out_ip[4], u8* out_ttl);
    int (*net_get_debug)(struct NetDebugInfo* out_debug);
    int (*video_set_mode)(int mode);
    int (*video_set_mode_ex)(int mode, int width, int height);
    int (*video_get_info)(struct VideoInfo* out_info);
    void (*video_clear)(u8 color);
    void (*video_put_pixel)(int x, int y, u8 color);
    void (*video_fill_rect)(int x, int y, int w, int h, u8 color);
    void (*video_draw_text)(int x, int y, u8 color, const char* text);
    void (*video_set_palette_rgb)(u8 index, u8 r, u8 g, u8 b);
    void (*video_blit_320x200)(const u8* frame_buffer);
    int (*mouse_get_state)(struct MouseState* out_state);
    void (*mouse_set_bounds)(int max_x, int max_y);
    void (*gpu_refresh)(void);
    usize (*gpu_get_count)(void);
    int (*gpu_get_info)(usize index, struct GpuInfo* out_info);
    int (*gpu_set_active)(const char* name);
    int (*net_http_get)(const char* url, char* out_data, usize out_size, usize* out_len);
    int (*term_exec_capture)(const char* command, char* out_data, usize out_size, usize* out_len);
    int (*net_tcp_connect)(const char* host, u16 port, u32 timeout_ms);
    int (*net_tcp_send)(const void* data, usize len);
    int (*net_tcp_recv)(void* data, usize max_len, usize* out_len, u32 timeout_ms);
    int (*net_tcp_close)(void);
    void* (*mem_alloc)(usize size);
    void* (*mem_realloc)(void* pointer, usize size);
    void (*mem_free)(void* pointer);
    void (*video_blit_rect)(const u8* frame_buffer, int source_stride,
                            int x, int y, int w, int h);
    void (*video_blit_frame)(const u8* frame_buffer, int source_stride);
    void (*display_refresh)(void);
    usize (*display_get_count)(void);
    int (*display_get_info)(usize index, struct DisplayAdapterInfo* out_info);
    int (*display_set_active)(const char* name);
    void (*audio_refresh)(void);
    usize (*audio_get_count)(void);
    int (*audio_get_info)(usize index, struct AudioInfo* out_info);
    int (*audio_set_active)(const char* name);
    int (*audio_open)(u32 sample_rate, u8 channels, u8 bits_per_sample);
    int (*audio_write)(const void* pcm, usize frame_count);
    void (*audio_stop)(void);
    int (*fs_get_file_size)(const char* path, usize* out_size);
    int (*fs_read_area)(const char* path, usize offset, void* data,
                        usize length, usize* out_read);
    const void* (*font_get_data)(int kind, usize* out_size);
    int (*font_set_data)(int kind, const void* data, usize size);
    void (*audio_poll)(void);
    usize (*audio_buffered_frames)(void);
    int (*audio_drain)(void);
    /* Frames accepted without waiting for playback; optional on older drivers. */
    usize (*audio_writable_frames)(void);
    /* Kernel owns the connected radio and its library/DMA lifetime. */
    int (*wifi_control)(u32 operation,const void* request,void* status,usize status_size);
    /* Exclusive raw input until release or process return. PID zero is valid. */
    int (*keyboard_capture)(int enabled);
    int (*keyboard_read_event)(struct KeyboardEvent* event);
    int (*keyboard_get_state)(u8* held, usize size, u32* modifiers);
    void (*yield)(void);
    int (*desktop_start)(int enabled);
    int (*window_surface)(struct GuiSurface* out);
    void (*window_region)(int x,int y,int width,int height);
    void (*window_present)(const u8* pixels,int stride);
    int (*console_attach)(int child_pid);
    int (*console_read)(u16* cells,usize count);
    int (*textdisp_get_info)(usize index,struct TextDisplayInfo* out);
    int (*textdisp_set_active)(const char* name);
    /* Monotonic milliseconds, wraps after approximately 49 days. */
    u32 (*uptime_ms)(void);
    int (*system_usage)(struct SystemUsage* out, usize size);
    /* Append-only ABI: older apps keep their offsets; new apps need this tail. */
    int (*proc_usage)(int pid, struct ProcessUsage* out, usize size);
    int (*monitor_control)(u32 operation, void* data, usize size);
    int (*desktop_control)(u32 operation, void* data, usize size);
    int (*user_control)(u32 operation,const struct UserRequest* request,struct UserInfo* out,usize size);
    int (*fs_symlink)(const char* target,const char* link);
    int (*fs_readlink)(const char* link,char* target,usize capacity);
    /* Owned TCP/UDP handles. Request layout is in NET/TCP.LIB/transport.h. */
    int (*net_transport)(u32 operation,void* request,usize size);
    /* Disk management: storage_api.h (mutations require superadmin).
       File metadata: fs_metadata.h (normal per-path permissions apply). */
    int (*storage_control)(u32 operation,void* request,usize size);
    /* Raw USB devices on unclaimed root ports: usb_api.h. */
    int (*usb_control)(u32 operation,void* request,usize size);
    /* Threads: entry(arg) runs as a separate task in this process (same memory,
       same ring, its own stack; 0 = 128 KiB). Returns a thread id, or -1.
       A process' threads are stopped when it exits or is killed. A thread may
       not use window/console APIs; its sockets close when it returns. */
    int (*thread_create)(sdos_thread_entry_t entry,void* arg,usize stack_size);
    /* 0 once the thread has returned, 1 if still running after timeout_ms
       (0 polls, 0xffffffff waits forever), -1 for an unknown id. */
    int (*thread_join)(int thread_id,u32 timeout_ms);
    /* Current directory of this process (threads share it, children inherit
       it). Relative paths ("X.TXT", "../A") passed to any file API, run_bin
       or proc_spawn are resolved against it; "~" is the home folder. A new
       login starts in its home. cwd_get: 0, or -1 if size is too small.
       cwd_set: 0, -1 bad path, -2 not a directory. */
    int (*cwd_get)(char* out,usize size);
    int (*cwd_set)(const char* path);
    /* Remote consoles for servers: pty_api.h. */
    int (*pty_control)(u32 operation,void* request,usize size);
    /* Starts SDOS again from the boot sector without a hardware reset: clears
       RAM and loads the files now on the boot disk. Only returns if that is not
       possible (-1, with the reason printed); SDOS then keeps running. */
    int (*power_semireboot)(u32 flags);
    /* Thread-local storage of the calling thread: x86_64 loads base into FS.
       New threads and programs start with 0. -1 on other targets. */
    int (*thread_set_tls)(void* base);
    /* Lists the loaded hardware drivers and resets one of them: driver_api.h. */
    int (*driver_control)(u32 operation,void* request,usize size);
    /* x86_64 ring 3: invalid memory accesses, bad instructions and divisions by
       zero of the calling thread go to handler instead of ending the program (0:
       end it again). The handler starts at the fault with all registers in
       *fault, which lies on the stack below the red zone, 16-byte aligned and
       with rsp pointing to it; it never returns to its caller but reloads the
       registers and leaves with iretq (ss is the last word it needs). Every
       thread sets its own. A stack without room for *fault ends the program.
       -1 on other targets. */
    int (*thread_set_fault_handler)(sdos_fault_handler_t handler);
    /* x86_64: blocks whole pages of memory from mem_alloc (MEM_PROTECT_*), for
       stack guards and stop signals. Freeing the memory ends it. 0 or -1. */
    int (*mem_protect)(void* address,usize size,u32 mode);
    /* The calling thread sleeps, using no processor time, until another thread of
       this process calls thread_wake(word) or timeout_ms (0xffffffff: no limit) are
       over. Only if *word is still value: 0 woken, 1 time over, 2 it is not.
       word 0: only the time counts. NULL on arm32. */
    int (*thread_wait)(const volatile u32* word,u32 value,u32 timeout_ms);
    /* Wakes at most count threads that wait for word; returns how many. */
    int (*thread_wake)(const volatile u32* word,int count);
    /* Replaces size bytes at offset inside a file, without writing the rest of it.
       The file does not grow. 0, or -1 (also for files in SDFS volumes and mounted
       network folders: write those whole). NULL on arm32. */
    int (*fs_write_area)(const char* path,usize offset,const void* data,usize size);
    /* x86_64 ring 3, for running programs of other systems: a SYSCALL instruction of
       the calling thread outside of the functions in this table does not enter SDOS
       but jumps to handler (0: ends that). rsp then points to 10 words below the red
       zone, 16-byte aligned: RAX, RDI, RSI, RDX, R10, R8, R9, RFLAGS, RIP (behind the
       instruction), RSP; the other registers are unchanged. The handler reloads them
       and jumps back itself. Every thread sets its own. -1 on other targets. */
    int (*thread_set_syscall_handler)(sdos_syscall_handler_t handler);
    /* x86_64: addresses for size bytes, a multiple of align (a power of two; 0: any),
       without memory behind them: each page gets some, zeroed, when it is first
       touched. A touch without free memory left faults. They end with the program or
       with mem_release, not mem_free. NULL if that is not possible (other targets). */
    void* (*mem_reserve)(usize size,usize align);
    /* For pages of a reservation. MEM_RELEASE_MEMORY: gives their memory back, they
       are zero again when touched. MEM_RELEASE_ADDRESSES: also ends the reservation if
       that is all of it, or cuts them off at its start or end. 0, or -1: not from
       mem_reserve of this process. */
    int (*mem_release)(void* address,usize size,u32 mode);
    /* Pages of a reservation show the memory at memory (from mem_alloc) from now on:
       the same bytes at a second address. Whole pages. Freed earlier, the memory is kept
       until they are released. 0 or -1. */
    int (*mem_alias)(void* address,void* memory,usize size);
    /* Memory of this process (from mem_alloc) belongs to the process pid from now on
       and everybody can use it as before. When that one ends, one of the programs that it
       has started since then (or that these have started) gets the memory; it is freed
       when none of them runs any more. 0, or -1: not ours, no such process, pages of
       it are blocked, or it is at most 2048 bytes and that program does not share memory
       with this one yet (x86_64). NULL on arm32. */
    int (*mem_give)(void* memory,int pid);
    /* Do pages of a reservation have memory behind them (1) or not yet (0)? *run gets
       the number of bytes from address on, at most size, for which the answer is the
       same. -1: not from mem_reserve of this process, or not possible. NULL on arm32. */
    int (*mem_present)(const void* address,usize size,usize* run);
    /* on: for the next 10 seconds, changes to folders and small pieces of files may stay in
       memory for up to half a minute before they go to the drive together, which is much faster on
       USB sticks. Everybody sees them at once, but losing power loses them: call it again
       every second or so only while that is all right. 0: writes everything now and ends it.
       2: like 1, and new files on /data (SDFS) are also written several at a time.
       0, or -1: not possible, or a write failed. */
    int (*fs_lazy_writes)(int on);
    /* x86_64: from now on this process has memory of its own at 0x400000-0x7fffff, zeroed,
       for programs of other systems that only run at these addresses. All threads see it,
       other processes do not: give them no pointers into it. It ends with the process.
       0 (also when it was there already), or -1: no memory, or another target. */
    int (*mem_window)(void);
    /* Environment variables such as PATH, for this program and those it starts: env_api.h.
       NULL on arm32. */
    int (*env_control)(u32 operation,void* request,usize size);
    /* Programs call each other through ports with names: ipc_api.h. */
    int (*ipc_control)(u32 operation,void* message,usize size);
};
#define MEM_RELEASE_MEMORY 0U
#define MEM_RELEASE_ADDRESSES 1U

typedef void (*user_entry_t)(const struct KernelApi* api);

#endif
