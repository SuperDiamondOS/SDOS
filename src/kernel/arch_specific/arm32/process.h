#ifndef SDOS_ARM_PROCESS_H
#define SDOS_ARM_PROCESS_H
#include "user_api.h"
extern const struct KernelApi arm_api;
int arm_spawn(const char* path,const char* args,int background);
int arm_kill(int pid);
int arm_process_list(usize index,struct ProcessInfo* out);
int arm_pid(void);
const char* arm_args(void);
int arm_console_attach(int pid);
void arm_input_release(int pid);
int arm_capturing(void);
int arm_capture_char(char c);
int arm_capture(const char*,char*,usize,usize*);
#endif
