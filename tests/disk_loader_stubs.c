/* What drivers.c needs from the rest of the kernel, for tests that do not look at it. */
#include "fat32.h"
__attribute__((weak)) int task_current(void) {return 0;}
__attribute__((weak)) int fat32_read_file(const char* path,void* out,usize capacity,usize* size) {
    (void)path;(void)out;(void)capacity;*size=0;return -1;
}
__attribute__((weak)) int fat32_get_mount_info(usize index,struct FsMountInfo* out) {(void)index;(void)out;return 0;}