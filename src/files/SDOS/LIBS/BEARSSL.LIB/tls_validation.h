/* Exception-aware X.509 adapter. Keep parsing, signatures, key usage and TLS
   authentication intact. Never turn a transport/protocol error into success. */
struct TlsValidation {
    const br_x509_class* vtable;
    br_x509_minimal_context* minimal;
    const struct KernelApi* api;
    unsigned exception, error;
    unsigned char* cert;
    usize length, used;
};
static int tls_der_item(const unsigned char** cursor,const unsigned char* end,
                        unsigned* tag,const unsigned char** data,usize* length) {
    const unsigned char* p=*cursor;if(end-p<2)return 0;
    *tag=*p++;usize n=*p++;
    if(n&128){unsigned bytes=n&127;n=0;if(!bytes||bytes>4||(usize)(end-p)<bytes)return 0;
        while(bytes--)n=(n<<8)|*p++;}
    if(n>(usize)(end-p))return 0;
    *data=p;*length=n;*cursor=p+n;return 1;
}
/* The minimum validator has no "ignore expiry" switch. Replay each complete
   certificate at its own notBefore, not at an arbitrary global fake date.
   Its normal parser still checks both dates and all other certificate fields. */
static int tls_cert_start_time(const unsigned char* cert,usize size,u32* days,u32* seconds) {
    const unsigned char *p=cert,*end=cert+size,*data;usize n;unsigned tag;
    if(!tls_der_item(&p,end,&tag,&data,&n)||tag!=0x30||p!=end)return 0;
    p=data;end=data+n;
    if(!tls_der_item(&p,end,&tag,&data,&n)||tag!=0x30)return 0;
    p=data;end=data+n;
    if(p<end&&*p==0xa0&&!tls_der_item(&p,end,&tag,&data,&n))return 0;
    for(unsigned i=0;i<4;i++)if(!tls_der_item(&p,end,&tag,&data,&n))return 0;
    if(tag!=0x30)return 0;
    p=data;end=data+n;
    if(!tls_der_item(&p,end,&tag,&data,&n)||!((tag==0x17&&n==13)||(tag==0x18&&n==15))||data[n-1]!='Z')return 0;
    unsigned parts[6]={0},at=0;
    for(unsigned i=0;i<6;i++)for(unsigned j=0;j<((i==0&&tag==0x18)?4U:2U);j++) {
        unsigned c=data[at++];if(c<'0'||c>'9')return 0;parts[i]=parts[i]*10+c-'0';
    }
    unsigned y=parts[0],m=parts[1],d=parts[2];
    if(tag==0x17)y+=y<50?2000:1900;
    if(!y||m<1||m>12||d<1||parts[3]>23||parts[4]>59||parts[5]>59)return 0;
    static const unsigned char md[]={31,28,31,30,31,30,31,31,30,31,30,31};
    unsigned leap=(y%4==0&&(y%100!=0||y%400==0));
    if(d>md[m-1]+(m==2&&leap))return 0;
    unsigned prior=y-1;
    *days=365*prior+prior/4-prior/100+prior/400+d+365;
    for(unsigned i=1;i<m;i++)*days+=md[i-1]+(i==2&&leap);
    *seconds=parts[3]*3600+parts[4]*60+parts[5];return 1;
}
static void tv_start(const br_x509_class** ctx,const char* name) {
    struct TlsValidation* v=(void*)ctx;v->error=0;
    v->minimal->vtable->start_chain(&v->minimal->vtable,
        (v->exception&HTTP_TLS_CERT_NAME)?0:name);
}
static void tv_cert(const br_x509_class** ctx,uint32_t length) {
    struct TlsValidation* v=(void*)ctx;
    v->length=length;v->used=0;
    if(v->exception&HTTP_TLS_CERT_TIME) {
        if(!length||length>65536){v->error=BR_ERR_X509_LIMIT_EXCEEDED;return;}
        v->cert=v->api->mem_alloc(length);
        if(!v->cert)v->error=BR_ERR_X509_LIMIT_EXCEEDED;
    } else v->minimal->vtable->start_cert(&v->minimal->vtable,length);
}
static void tv_append(const br_x509_class** ctx,const unsigned char* data,size_t length) {
    struct TlsValidation* v=(void*)ctx;if(v->error)return;
    if(v->exception&HTTP_TLS_CERT_TIME) {
        if(length>v->length-v->used){v->error=BR_ERR_X509_EXTRA_ELEMENT;return;}
        memcpy(v->cert+v->used,data,length);v->used+=length;
    } else v->minimal->vtable->append(&v->minimal->vtable,data,length);
}
static void tv_end_cert(const br_x509_class** ctx) {
    struct TlsValidation* v=(void*)ctx;
    if(v->exception&HTTP_TLS_CERT_TIME) {
        u32 days,seconds;
        if(!v->error) {
            if(v->used!=v->length||!tls_cert_start_time(v->cert,v->length,&days,&seconds))v->error=BR_ERR_X509_BAD_TIME;
            else {
                br_x509_minimal_set_time(v->minimal,days,seconds);
                v->minimal->vtable->start_cert(&v->minimal->vtable,(u32)v->length);
                v->minimal->vtable->append(&v->minimal->vtable,v->cert,v->length);
            }
        }
        v->api->mem_free(v->cert);v->cert=0;
    }
    if(!v->error)v->minimal->vtable->end_cert(&v->minimal->vtable);
}
static unsigned tv_end(const br_x509_class** ctx) {
    struct TlsValidation* v=(void*)ctx;if(v->error)return v->error;
    unsigned error=v->minimal->vtable->end_chain(&v->minimal->vtable);
    return error==BR_ERR_X509_NOT_TRUSTED&&(v->exception&HTTP_TLS_CERT_TRUST)?0:error;
}
static const br_x509_pkey* tv_key(const br_x509_class*const* ctx,unsigned* usage) {
    const struct TlsValidation* v=(const void*)ctx;
    return v->minimal->vtable->get_pkey(&v->minimal->vtable,usage);
}
static const br_x509_class tls_validation_vtable={sizeof(struct TlsValidation),
    tv_start,tv_cert,tv_append,tv_end_cert,tv_end,tv_key};
