#ifndef SDOS_VOLUME_H
#define SDOS_VOLUME_H
#include "user_api.h"
int volume_init(void);
int volume_virtual_permissions(void);
int volume_resolve(const char* path,char* out,usize capacity,int follow_last);
int volume_check(const char* path,u32 uid,u32 groups,int write);
int volume_is_metadata(const char* path);
void volume_note_write(const char* path);
int volume_protect_home(const char* name,u32 uid);
int volume_protect_home_path(const char* home,u32 uid);
int volume_next_uid(u32 first,u32* out);
int volume_symlink(const char* target,const char* link);
int volume_readlink(const char* link,char* target,usize capacity);
int volume_delete_link(const char* path);
int volume_list_extra(const char* path,usize index,struct FsDirEntry* out,usize* physical_index);
#endif
