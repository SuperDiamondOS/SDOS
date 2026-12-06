#ifndef SDOS_WEB_API_H
#define SDOS_WEB_API_H
#include "user_api.h"
/* No QuickJS-owned values cross the library boundary. Reply buffers belong
   to the host and remain valid until the callback returns to the engine. */
struct WebReply {int kind;double number;const void* data;usize length;};
typedef int (*web_host_call)(void*,const char*,const char*,const double*,usize,
                             const u8*,usize,struct WebReply*);
/* Private optional host reply (kind 4) to frame-initial. Only cached trusted
   support sources and a native empty document are admitted, never page code.
   No JSValue crosses this protocol and the public API3 entry guards remain. */
struct WebInitialFrame {
    web_host_call host;
    void* opaque;
    const char* source[7];
    usize length[7];
    const char* base;
    int id,parent,width,height;
    unsigned nodes[4]; /* document, html, head, body */
};
struct WebApi {
    u32 version;
    int (*open)(const struct KernelApi*,web_host_call,void*);
    int (*eval)(const char*,usize,const char*);
    int (*call)(const char*,const char*,const double*,usize,const u8*,usize);
    int (*jobs)(void);
    void (*close)(void);
    const char* (*error)(void);
    const u32* (*canvas)(int,int*,int*);
    /* Version 2: safe from a host callback, no JS entry; 0x0/null releases. */
    int (*image_upload)(int,int,int,const u32*);
    /* Version 3: one runtime, up to 16 isolated contexts including root 0.
       Positive child IDs are generation-tagged and never reused in this load.
       eval/call accept root 0; frame_close rejects root (use close instead).
       All entries except image_upload/error/canvas reject JS/native reentry.
       Closed realms immediately lose host access; queued jobs are quarantined
       until drained by jobs(). Exhausted/quarantined slots make open fail.
       No JSValue crosses this ABI. Each realm captures its own __native with
       packMessage(value)/unpackMessage(ArrayBuffer), limited to 1 MiB of copied
       serialized data, references enabled, bytecode/shared buffers disabled.
       Clone traversal is bounded (65536 objects, bounded array expansion);
       unsupported values/accessors or excessive work throw DataCloneError.
       Host supplies globally unique canvas IDs and releases child canvases. */
    int (*frame_open)(web_host_call,void*);
    int (*frame_eval)(int,const char*,usize,const char*);
    int (*frame_call)(int,const char*,const char*,const double*,usize,const u8*,usize);
    int (*frame_close)(int);
};
typedef const struct WebApi* (*web_api_t)(void);
/* Independently resolved export: older API3 libraries safely lack it. Workers
   never share JS values or job queues with windows or with another worker.
   Requires an open WebApi instance; every entry keeps its busy/stack guards.
   Four workers, 8 MiB each, 256 KiB source, 100 ms evaluation/callback budget,
   20 ms / 32-job microtask slices. close discards pending jobs immediately. */
struct WebWorkerApi {
    u32 version;
    int (*open)(web_host_call,void*);
    int (*eval)(int,const char*,usize,const char*);
    int (*call)(int,const char*,const char*,const double*,usize,const u8*,usize);
    int (*jobs)(int);
    int (*close)(int);
    const char* (*error)(void);
};
typedef const struct WebWorkerApi* (*web_worker_api_t)(void);
#endif
