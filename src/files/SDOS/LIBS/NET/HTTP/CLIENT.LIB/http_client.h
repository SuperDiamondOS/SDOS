#ifndef SDOS_HTTP_CLIENT_H
#define SDOS_HTTP_CLIENT_H

#include "user_api.h"
#include "tls_policy.h"

#define HTTP_RESPONSE_LOCATION_MAX 1024U
#define SDOS_HTTP_CLIENT_LIBRARY "/SDOS/LIBS/NET/HTTP/CLIENT.LIB"
#define HTTP_ERR_TRANSPORT_LOAD -9
#define HTTP_ASYNC_UNSUPPORTED -10
#define HTTP_ASYNC_TIMEOUT -11
#define HTTP_ASYNC_REDIRECT -12

struct HttpResponse {
    int status;
    int error;
    usize body_length;
    usize redirects;
    char location[HTTP_RESPONSE_LOCATION_MAX];
    char final_url[HTTP_RESPONSE_LOCATION_MAX];
    char* body;
    usize body_capacity;
    int body_owned;
    char* headers;
    usize headers_length;
    usize headers_capacity;
    int headers_owned;
};

struct HttpStreamSink {
    void* context;
    int (*headers)(void* context, const struct HttpResponse* response);
    int (*data)(void* context, const u8* data, usize size);
};
struct HttpAsyncRequest;
/* GET only. open returns 0 with an owned request, or a negative error and NULL.
   HTTPS is unsupported (including followed redirects); Location and headers
   remain available on redirect failure. No downgrade or TLS retry is attempted.
   tcp_start may resolve DNS/ARP during open. Poll never starts a new connection:
   with follow_redirects set, an HTTP redirect returns HTTP_ASYNC_REDIRECT so the
   caller can resolve Location and reopen outside its bounded I/O pump. With
   follow_redirects clear, redirects are ordinary completed HTTP responses.
   Each request owns an independent socket. api, response and sink.context must
   outlive it; sink and request headers are copied. Response must be fresh.
   poll returns 0 pending, 1 complete, or a sticky negative error. byte_budget
   limits wire bytes per poll (send <=512, receive <=4096). Zero performs only
   timeout/terminal checks, including socket cleanup when a deadline expires.
   Only poll invokes sink callbacks. They must be bounded native callbacks, not
   JS entry points, and must not close/reenter this request. No body is allocated.
   Requires uptime_ms; idle timeout is 8s, total request timeout is 60s.
   close cancels/releases the request, but response headers remain caller-owned:
   call http_response_free separately, after close. close(NULL) is harmless. */
int http_async_open(const struct KernelApi* api, const char* url,
                    const char* request_headers, int follow_redirects,
                    const struct HttpStreamSink* sink,
                    struct HttpResponse* response, struct HttpAsyncRequest** out);
int http_async_poll(struct HttpAsyncRequest* request, usize byte_budget);
void http_async_close(struct HttpAsyncRequest* request);
/* Internal transport contract: 0 continues, 1 finishes, negative aborts.
   Both plain TCP and decrypted TLS bytes use the same HTTP framing parser. */
struct HttpRawSink {
    void* context;
    int (*receive)(void* context, const u8* data, usize size);
};
int http_request_stream(const struct KernelApi* api,const char* url,
                        const char* request_headers,int follow_redirects,
                        const struct HttpStreamSink* sink,
                        struct HttpResponse* response);

int http_request(const struct KernelApi* api, const char* url,
                 char* out_data, usize out_size, int follow_redirects,
                 struct HttpResponse* out_response);
int http_request_alloc(const struct KernelApi* api, const char* url,
                       int follow_redirects, struct HttpResponse* out_response);
int http_request_body_alloc(const struct KernelApi* api,
                            const char* method, const char* url,
                            const char* content_type,
                            const void* body, usize body_length,
                            int follow_redirects,
                            struct HttpResponse* out_response);
int http_request_ex_alloc(const struct KernelApi* api,
                          const char* method, const char* url,
                          const char* content_type,
                          const void* body, usize body_length,
                          const char* request_headers,
                          int follow_redirects,
                          struct HttpResponse* out_response);
void http_response_free(const struct KernelApi* api,
                         struct HttpResponse* response);

/* Appended export: http_request_policy. Normal supported methods may carry an exception.
   The policy is checked per redirect hop; cross-origin hops lose it forever.
   Uploads are never automatically retried; cross-origin body-preserving
   redirects under an exception fail closed. NULL policy retains strict TLS. */
typedef int (*http_request_policy_t)(const struct KernelApi*,const char*,const char*,
    const char*,const void*,usize,const char*,int,struct HttpResponse*,const struct HttpTlsPolicy*);
typedef int (*http_stream_policy_t)(const struct KernelApi*,const char*,const char*,int,
    const struct HttpStreamSink*,struct HttpResponse*,const struct HttpTlsPolicy*);

#endif
