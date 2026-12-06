/* No mutable global transport policy. Every operation snapshots tab consent,
   pins its optional export, and drops it when returning to the caller. */
static int browser_tls_library(const struct KernelApi* api,const char* name,void** symbol) {
    *symbol=0;if(!api->lib_open||!api->lib_get_export||!api->lib_close)return -1;
    int handle=api->lib_open(SDOS_HTTP_CLIENT_LIBRARY);
    if(handle<=0)return -1;
    *symbol=api->lib_get_export(handle,name);
    if(!*symbol){api->lib_close(handle);return -1;}
    return handle;
}
static int browser_tls_allocated(const struct KernelApi* api,http_request_ex_alloc_t request,
    const char* method,const char* url,const char* type,const void* body,usize size,const char* headers,
    int follow,struct HttpResponse* response,const struct HttpTlsPolicy* policy) {
    if(!policy)return request(api,method,url,type,body,size,headers,follow,response);
    struct HttpTlsPolicy snapshot=*policy;void* symbol;
    int handle=browser_tls_library(api,"http_request_policy",&symbol);
    if(handle<0)return response->error=-5;
    int rc=((http_request_policy_t)symbol)(api,method,url,type,body,size,headers,follow,response,&snapshot);
    api->lib_close(handle);return rc;
}
static int browser_tls_stream(const struct KernelApi* api,http_request_stream_t request,
    const char* url,const char* headers,int follow,const struct HttpStreamSink* sink,
    struct HttpResponse* response,const struct HttpTlsPolicy* policy) {
    if(!policy)return request(api,url,headers,follow,sink,response);
    struct HttpTlsPolicy snapshot=*policy;void* symbol;
    int handle=browser_tls_library(api,"http_stream_policy",&symbol);
    if(handle<0)return response->error=-5;
    int rc=((http_stream_policy_t)symbol)(api,url,headers,follow,sink,response,&snapshot);
    api->lib_close(handle);return rc;
}
