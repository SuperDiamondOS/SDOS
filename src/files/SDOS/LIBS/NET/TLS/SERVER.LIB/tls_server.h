#ifndef SDOS_TLS_SERVER_H
#define SDOS_TLS_SERVER_H
#include "user_api.h"

#define SDOS_TLS_SERVER_LIBRARY "/SDOS/LIBS/NET/TLS/SERVER.LIB"
#define SDOS_TLS_SERVER_VERSION 1U
#define SDOS_TLS_CERT_MAX 640U
/* Fixed-width persistent format. The checksum detects damage, not tampering. */
struct TlsServerIdentity {
    u32 size,version;
    u8 address[4],key[32],serial[16];
    u32 certificate_length;
    u8 certificate[SDOS_TLS_CERT_MAX],checksum[32];
};
typedef int (*tls_server_random_fn)(u8*,usize);
enum { TLS_SERVER_CLOSED=1, TLS_SERVER_RECV_RECORD=2, TLS_SERVER_SEND_RECORD=4,
       TLS_SERVER_RECV_APP=8, TLS_SERVER_SEND_APP=16 };
struct TlsServerApi {
    u32 size,version;
    int (*identity)(struct TlsServerIdentity*,const u8[4],tls_server_random_fn);
    int (*validate)(const struct TlsServerIdentity*);
    /* Reissues the certificate for a changed management IP, keeping its key. */
    int (*readdress)(struct TlsServerIdentity*,const u8[4]);
    void* (*open)(const struct KernelApi*,const struct TlsServerIdentity*,tls_server_random_fn);
    void (*destroy)(void*);
    u32 (*state)(void*);
    u32 (*receive_capacity)(void*);
    u32 (*receive_record)(void*,const void*,u32);
    u32 (*send_record)(void*,void*,u32);
    u32 (*receive_app)(void*,void*,u32);
    u32 (*send_app)(void*,const void*,u32);
    void (*flush)(void*);
    void (*close)(void*);
    int (*error)(void*);
    void (*fingerprint)(const struct TlsServerIdentity*,u8[32]);
};
const struct TlsServerApi* tls_server_api(void);
#endif
