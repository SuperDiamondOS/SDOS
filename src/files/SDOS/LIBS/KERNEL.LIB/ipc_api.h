#ifndef SDOS_IPC_API_H
#define SDOS_IPC_API_H
#ifndef USER_API_H    /* that has these types too */
#include "types.h"
#endif
/* KernelApi.ipc_control(operation, struct IpcMessage*, size): programs call each other. One opens
   a port with a name and answers; others call the port and wait for the answer. size is that of
   the struct with its room for data behind it (capacity). The kernel tells the server who calls. */
#define IPC_OPEN 1U      /* port in: from now on this program answers there, until it ends */
#define IPC_CLOSE 2U     /* port in */
#define IPC_CALL 3U      /* port, length, data, timeout_ms in; length and data of the answer out */
#define IPC_RECEIVE 4U   /* port, timeout_ms in; id, caller, length, data out. Then IPC_REPLY it */
#define IPC_REPLY 5U     /* id, length, data in */
#define IPC_NAME_MAX 32U          /* with the 0 at the end. Names from "sdos." on: administrators only */
#define IPC_DATA_MAX 262144U
#define IPC_FOREVER 0xffffffffU   /* timeout_ms; 0 does not wait at all */
enum {
    IPC_INVALID=-1, IPC_DENIED=-2,
    IPC_NO_PORT=-3,    /* nobody answers there, or it ended meanwhile */
    IPC_TAKEN=-4, IPC_TIMEOUT=-5,
    IPC_SMALL=-6,      /* capacity is less than length, which says how much is needed; a received
                          call stays, an answer is lost */
    IPC_GONE=-7,       /* the caller no longer waits */
    IPC_FULL=-8        /* no memory, or too many calls */
};
struct IpcMessage {
    u32 size;                  /* sizeof(struct IpcMessage) */
    u32 timeout_ms, id, length, capacity;
    int pid;                   /* of the caller */
    u32 uid;                   /* its user; owner: the person behind an app user, else the same */
    u32 owner, superadmin;
    char port[IPC_NAME_MAX];
    char data[];
};
#endif