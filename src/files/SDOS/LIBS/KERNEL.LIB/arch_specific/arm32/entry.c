#include "user_api.h"
static const struct KernelApi* api;
void lib_init(const struct KernelApi* value) {api=value;}
const struct KernelApi* lib_get_api(void) {return api;}
int fs_read_file(const char* path,void* data,usize size,usize* got) {
    return api&&api->fs_read_file?api->fs_read_file(path,data,size,got):-1;
}
int fs_write_file(const char* path,const void* data,usize size) {
    return api&&api->fs_write_file?api->fs_write_file(path,data,size):-1;
}
int run_bin(const char* path) {return api&&api->run_bin?api->run_bin(path):-1;}
int proc_spawn(const char* path,const char* args,int background) {
    return api&&api->proc_spawn?api->proc_spawn(path,args,background):-1;
}
