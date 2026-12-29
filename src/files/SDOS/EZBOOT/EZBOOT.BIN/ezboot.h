#ifndef SDOS_EZBOOT_H
#define SDOS_EZBOOT_H
#include "user_api.h"
#define EZBOOT_PATH "/SDOS/EZBOOT/EZBOOT.BIN"
#define EZBOOT_DIRECTORY "/home/_system/AppData/ezboot"
#define EZBOOT_FLAG EZBOOT_DIRECTORY "/oobe_completed.bool"
#define EZBOOT_CONFIG EZBOOT_DIRECTORY "/config.json"
#define EZBOOT_SERVICES "/home/_system/services"
#define EZBOOT_SYSTEM_SERVICES "/SDOS/EZBOOT/SERVICES"   /* those that come with SDOS */
int ez_json_string(const char* json,const char* key,char* out,usize cap);
int ez_equal(const char*,const char*);
void ez_copy(char*,const char*,usize);
void ez_wipe(void*,usize);
void ez_services(const struct KernelApi*);
int ez_launch(const struct KernelApi*,u32,const char*,const char*);
#endif
