#ifndef SDOS_USERS_H
#define SDOS_USERS_H
#include "types.h"
#include "users_api.h"
int users_init(void);
/* Explicit boot-only, SYS-only identity; never reads/writes the account DB. */
int users_enter_recovery(void);
int users_in_recovery(void);
/* Boot diagnostics only; never exposes database contents or credentials. */
const char* users_init_error(void);
int users_control(u32 operation,const struct UserRequest* request,struct UserInfo* out,usize size);
int users_fs_prepare(const char* path,char* out,usize capacity,int write);
int users_fs_prepare_mode(const char* path,char* out,usize capacity,int write,int follow_last);
int users_normalize_path(const char* path,char* out,usize capacity);
void users_fs_internal(int change);
int users_fs_is_internal(void);
int users_identity(u32* uid,u32* groups);
/* May the running program use this (USER_RIGHT_ in users_api.h)? Weak: tests link parts without users.c. */
int users_right(u32 bit) __attribute__((weak));
#define users_refused(bit) (users_right&&!users_right(bit))
struct ProcessInfo;
/* Takes out what the running program may not know: arguments (they can have passwords), with all also paths. */
void users_hide_process(struct ProcessInfo* p,int all) __attribute__((weak));
int users_can_control(int task);
int users_task_for_pid(int pid);
/* Privileged boot/supervisor spawning; identity is assigned before scheduling. */
int users_spawn_as(const char* path,const char* args,u32 uid);
int users_uid_exists(u32 uid);
/* App users (auid.h). The owner of one; other users own themselves. */
u32 users_owner(u32 uid);
/* For the current program, if it runs as an app user: 0 allowed, -1 not. Otherwise 1. path is resolved. */
int users_app_access(const char* path,int write);
/* The same for following the link at this path: also those outside of people's homes. Where the
   link leads is checked separately. */
int users_app_link(const char* path);
/* May the current program run this program or load this library? */
int users_run_allowed(const char* path,int ring0);
/* users.c has checked who asks. on: also on the screen and console of that task. */
int users_spawn_app(const char* path,const char* args,u32 auid);
int users_spawn_on(const char* path,const char* args,u32 uid,int on);
#endif
