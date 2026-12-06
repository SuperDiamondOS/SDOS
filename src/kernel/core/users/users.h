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
int users_can_control(int task);
int users_task_for_pid(int pid);
/* Privileged boot/supervisor spawning; identity is assigned before scheduling. */
int users_spawn_as(const char* path,const char* args,u32 uid);
int users_uid_exists(u32 uid);
#endif
