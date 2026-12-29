#ifndef SDOS_IPC_H
#define SDOS_IPC_H
#include "types.h"
int ipc_control(u32 operation,void* message,usize size);
/* A task ended: its calls and, if it was a whole program, its ports go. */
void ipc_release_owner(int task);
#endif