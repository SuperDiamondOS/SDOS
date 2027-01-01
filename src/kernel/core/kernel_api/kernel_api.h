#ifndef KERNEL_API_H
#define KERNEL_API_H

#include "types.h"
#include "user_api.h"
struct KernelExtApi;
int kernel_api_lib_open_owned(const char* path, int owner);
int kernel_api_lib_owner(int handle);              /* the task that opened it, 0 the kernel, -2 no such library */
/* For a library a program has just opened: closes it again and returns -8 if a permission or the
   AppOS mode (users_run_allowed) does not let that program use it. */
int kernel_api_lib_checked(const char* path, int handle);
void kernel_api_lib_release_owner(int owner);
/* i686/arm32: loads a relocatable ELF app into its own heap allocation. */
int kernel_api_load_app_image_at(const char* path, void** allocation, user_entry_t* entry,
                                 usize* image_base, usize* image_size);
void kernel_api_configure_heap(const struct KernelExtApi* boot);
void kernel_api_yield(void);
int kernel_api_system_usage(struct SystemUsage* out, usize size);
int kernel_api_proc_usage(int pid, struct ProcessUsage* out, usize size);
/* Memory that ring 3 code may read and write (the user heap). */
void* kernel_api_user_mem_alloc(usize size);
/* For page tables: memory that ring 3 code can never touch, or 0 (x86_64; one heap elsewhere). */
void* kernel_api_table_alloc(usize size);
void* kernel_api_image_alloc(usize size);
void* kernel_api_user_alloc(usize size);
void* kernel_api_user_realloc(void* pointer, usize size);
void kernel_api_user_free(void* pointer);         /* mem_free of programs */
usize kernel_api_allocation_size(void* pointer);
void kernel_api_owned_usage(int pid, struct ProcessUsage* out);
void kernel_api_mem_release_owner(int pid);
void kernel_api_window_present(const u8*,int);
int kernel_api_console_attach(int pid);

void kernel_api_power_shutdown(void);
/* The ACPI table with this signature, or 0. */
const void* kernel_api_acpi_table(const char signature[4]);
void kernel_api_power_reboot(void);
int kernel_api_power_semireboot(u32 flags);
void kernel_api_power_suspend(void);
void kernel_api_power_hibernate(void);
int kernel_api_hibernation_restore(void);
int kernel_api_fs_read_file(const char* path, void* data, usize max_size, usize* out_size);
int kernel_api_fs_read_area(const char* path, usize offset, void* data,
                            usize length, usize* out_read);
int kernel_api_fs_write_file(const char* path, const void* data, usize size);
int kernel_api_fs_append_file(const char* path, const void* data, usize size);
int kernel_api_fs_delete_file(const char* path);
int kernel_api_fs_mkdir(const char* path);
int kernel_api_fs_rmdir(const char* path);
int kernel_api_fs_rename(const char* old_path, const char* new_path);
int kernel_api_fs_is_dir(const char* path);
int kernel_api_fs_is_file(const char* path);
int kernel_api_fs_get_file_size(const char* path, usize* out_size);
usize kernel_api_fs_get_mount_count(void);
int kernel_api_fs_get_mount_info(usize index, struct FsMountInfo* out_info);
int kernel_api_fs_list_dir(const char* path, usize index, struct FsDirEntry* out_entry);
int kernel_api_run_bin(const char* path);
int kernel_api_run_bin_with_args(const char* path, const char* args);
const char* kernel_api_get_command_line(void);
int kernel_api_proc_spawn(const char* path, const char* args, int background);
int kernel_api_proc_kill(int pid);
int kernel_api_proc_list(usize index, struct ProcessInfo* out_info);
int kernel_api_proc_getpid(void);
int usb_api_control(u32 operation,void* request,usize size);
int kernel_api_thread_create(void (*entry)(void*),void* arg,usize stack_size);
int kernel_api_thread_join(int thread_id,u32 timeout_ms);
int kernel_api_cwd_get(char* out,usize size);
int kernel_api_cwd_set(const char* path);
/* The task owning a thread's process resources (the task itself otherwise). */
int kernel_api_process_task(int task);
/* Path and load base of the loaded library containing address, or 0. */
const char* kernel_api_lib_containing(usize address,usize* base);
void usb_api_release_owner(int task);
int kernel_api_lib_open(const char* path);
void* kernel_api_lib_get_export(int handle, const char* name);
/* Table entry slot: handle and path of a library the kernel itself opened, 0 if
   there is none in this entry, -1 after the end of the table. */
int kernel_api_lib_slot(u32 slot,const char** path);
int kernel_api_lib_close(int handle);
int kernel_api_rtc_get_time(struct RtcDateTime* out_time);
int kernel_api_rtc_set_time(const struct RtcDateTime* in_time);
int kernel_api_net_get_info(struct NetInfo* out_info);
int kernel_api_net_send_test(void);
void kernel_api_net_poll(void);
int kernel_api_net_resolve_host(const char* host, u8 out_ip[4]);
int kernel_api_net_ping_host(const char* host, u32 timeout_ms, u32* out_rtt_ms, u8 out_ip[4], u8* out_ttl);
int kernel_api_net_get_debug(struct NetDebugInfo* out_debug);
int kernel_api_net_http_get(const char* url, char* out_data, usize out_size, usize* out_len);
int kernel_api_net_tcp_connect(const char* host, u16 port, u32 timeout_ms);
int kernel_api_net_tcp_send(const void* data, usize len);
int kernel_api_net_tcp_recv(void* data, usize max_len, usize* out_len, u32 timeout_ms);
int kernel_api_net_tcp_close(void);
void kernel_api_mem_disown(void* pointer);
/* x86_64, for the page tables of programs (views.h). Memory that every program may use: */
void* kernel_api_shared_mem_alloc(usize size);
/* Is any of the 2 MiB from address on memory of programs? Which of its 512 pages may the
   program pid see (returns how many)? May it see this page, or what belongs to owner? */
int kernel_api_program_chunk(unsigned long address);
unsigned kernel_api_program_seen(unsigned long address, int pid, unsigned long long seen[8]);
int kernel_api_program_page(unsigned long address, int pid);
int kernel_api_shares_memory(int pid, int owner);
/* One more (1) or one less (-1) address shows this page of programs' memory (reserve.h). */
void kernel_api_page_aliased(unsigned long address, int change);
/* A call that used memory of a program is over: free what was kept for it. */
void kernel_api_memory_kept(void);
void* kernel_api_mem_alloc(usize size);
void* kernel_api_mem_realloc(void* pointer, usize size);
void kernel_api_mem_free(void* pointer);
int kernel_api_video_set_mode(int mode);
int kernel_api_video_set_mode_ex(int mode, int width, int height);
int kernel_api_video_get_info(struct VideoInfo* out_info);
void kernel_api_video_clear(u8 color);
void kernel_api_video_put_pixel(int x, int y, u8 color);
void kernel_api_video_fill_rect(int x, int y, int w, int h, u8 color);
void kernel_api_video_draw_text(int x, int y, u8 color, const char* text);
void kernel_api_video_set_palette_rgb(u8 index, u8 r, u8 g, u8 b);
void kernel_api_video_blit_320x200(const u8* frame_buffer);
void kernel_api_video_blit_rect(const u8* frame_buffer, int source_stride,
                                int x, int y, int w, int h);
void kernel_api_video_blit_frame(const u8* frame_buffer, int source_stride);
int kernel_api_mouse_get_state(struct MouseState* out_state);
void kernel_api_mouse_set_bounds(int max_x, int max_y);
void kernel_api_gpu_refresh(void);
usize kernel_api_gpu_get_count(void);
int kernel_api_gpu_get_info(usize index, struct GpuInfo* out_info);
int kernel_api_gpu_set_active(const char* name);
void kernel_api_display_refresh(void);
usize kernel_api_display_get_count(void);
int kernel_api_display_get_info(usize index, struct DisplayAdapterInfo* out_info);
int kernel_api_display_set_active(const char* name);
struct MonitorPrimaryInfo;
int kernel_api_display_check_mode(int width,int height);
int kernel_api_display_primary_info(struct MonitorPrimaryInfo* out);
void kernel_api_audio_refresh(void);
usize kernel_api_audio_get_count(void);
int kernel_api_audio_get_info(usize index, struct AudioInfo* out_info);
int kernel_api_audio_set_active(const char* name);
int kernel_api_audio_open(u32 sample_rate, u8 channels, u8 bits_per_sample);
int kernel_api_audio_write(const void* pcm, usize frame_count);
void kernel_api_audio_stop(void);
void kernel_api_audio_poll(void);
usize kernel_api_audio_buffered_frames(void);
int kernel_api_audio_drain(void);
void kernel_api_fonts_init(void);
const void* kernel_api_font_get_data(int kind, usize* out_size);
int kernel_api_font_set_data(int kind, const void* data, usize size);
int kernel_api_term_exec_capture(const char* command, char* out_data, usize out_size, usize* out_len);
char kernel_api_read_char(void);
char kernel_api_read_char_nonblock(void);
const struct KernelApi* kernel_api_get_table(void);

#endif
