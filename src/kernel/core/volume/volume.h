#ifndef SDOS_VOLUME_H
#define SDOS_VOLUME_H
#include "user_api.h"
int volume_init(void);
int volume_virtual_permissions(void);
int volume_resolve(const char* path,char* out,usize capacity,int follow_last);
int volume_check(const char* path,u32 uid,u32 groups,int write);
int volume_is_metadata(const char* path);
/* Follows links as the kernel, whatever the current user may read. */
int volume_resolve_system(const char* path,char* out,usize cap);
/* 1 only if a rule for one of these groups says so. */
int volume_group_right(const char* path,u32 groups,int write);
/* May uid run ring 0 code from here? Yes unless a rule says no. */
int volume_device_right(u32 bit,u32 uid,u32 groups);
int volume_ring0(const char* path,u32 uid,u32 groups);
int volume_rule_get(struct UserPermissionRequest* r);
int volume_rule_set(const struct UserPermissionRequest* r);void volume_note_write(const char* path);
int volume_protect_home(const char* name,u32 uid);
int volume_protect_home_path(const char* home,u32 uid);
int volume_next_uid(u32 first,u32* out);
int volume_symlink(const char* target,const char* link);
int volume_readlink(const char* link,char* target,usize capacity);
int volume_delete_link(const char* path);
int volume_list_extra(const char* path,usize index,struct FsDirEntry* out,usize* physical_index);
#endif
