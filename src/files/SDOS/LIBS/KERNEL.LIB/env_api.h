#ifndef SDOS_ENV_API_H
#define SDOS_ENV_API_H
#ifndef USER_API_H    /* that has these types too */
#include "types.h"
#endif
/* KernelApi.env_control(operation, struct EnvRequest*, size): environment variables, such as PATH.
   The system has a set of them, made by the scripts in /SDOS/env (ENV.BIN runs them when SDOS starts).
   A program sees the set of the program that started it, or else that of the system. What it changes
   holds for itself, its threads and the programs it starts from then on, never for others. */
#define ENV_LIST 1U      /* index in; name and value out. ENV_NONE after the last one */
#define ENV_GET 2U       /* name in; value out. ENV_NONE: there is no such variable */
#define ENV_SET 3U       /* name and value in */
#define ENV_UNSET 4U     /* name in */
#define ENV_CLEAR 5U     /* removes all variables of this program */
#define ENV_PUBLISH 6U   /* administrators only: the variables of this program become those of the system */
#define ENV_RESET 7U     /* back to the variables of the system, also when they change later */
#define ENV_NAME_MAX 64U     /* with the 0 at the end; letters, digits and _, no digit first */
#define ENV_VALUE_MAX 4096U
enum { ENV_NONE=1, ENV_INVALID=-1, ENV_PERMISSION=-2, ENV_FULL=-3 /* 64 KiB together, or no memory */ };
struct EnvRequest {
    u32 size, index;
    char name[ENV_NAME_MAX], value[ENV_VALUE_MAX];
};
#endif
