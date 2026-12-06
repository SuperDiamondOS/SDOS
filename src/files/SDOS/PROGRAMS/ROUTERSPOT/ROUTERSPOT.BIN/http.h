#ifndef RS_HTTP_H
#define RS_HTTP_H
#include "routerspot.h"
struct RsRequest {char method[8],path[32],host[64],origin[64],referer[256],cookie[512],type[80],site[24];u32 length,seen;};
void rs_dispatch(struct RsApp*,struct RsClient*,struct RsRequest*,const char*);
void rs_page(struct RsApp*,struct RsClient*,struct RsSession*);
void rs_admin_page(struct RsApp*,struct RsClient*,struct RsSession*);
int rs_form_parse(struct RsForm*,const char*,u32);
int rs_form_field(const char*);
void rs_form_error(struct RsApp*,struct RsClient*,struct RsSession*,const struct RsForm*,const char*);
int rs_cookie(char[65],const char*,const char*);
#endif
