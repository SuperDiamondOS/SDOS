#ifndef SDOS_PTY_API_H
#define SDOS_PTY_API_H
#include "user_api.h"
/* Remote consoles, for servers such as SSHD: KernelApi.pty_control.
   A program started with PTY_SPAWN, and everything it starts, prints to and
   reads keys from the console instead of the computer's screen and keyboard.
   A console belongs to the task (thread) that opened it and is closed with it;
   closing stops the programs still attached to it. */
#define PTY_OPEN 1U    /* flags, columns, rows in; id out */
#define PTY_SPAWN 2U   /* path, args: runs as the calling task's user; pid out */
#define PTY_READ 3U    /* never waits. data/length in, transferred out.
                          PTY_PENDING: nothing yet, PTY_ENDED: the program has
                          ended and all its output was read */
#define PTY_WRITE 4U   /* never waits. Accepts what fits, see transferred */
#define PTY_RESIZE 5U  /* columns, rows */
#define PTY_CLOSE 6U
#define PTY_OK 0
#define PTY_ENDED 1
#define PTY_PENDING 2
#define PTY_INVALID -1
#define PTY_LIMIT -2
/* Without PTY_TERMINAL (a command whose output is being saved) nothing is
   translated. With it, output uses CR LF and ANSI colours, and input accepts
   what terminals send: CR, DEL and arrow key sequences. Ctrl+C stops the
   program the shell is waiting for. */
#define PTY_TERMINAL 1U
struct PtyRequest {
    u32 size,id,flags,columns,rows;
    int pid;
    const char* path;
    const char* args;
    void* data;
    usize length,transferred;
};
#endif
