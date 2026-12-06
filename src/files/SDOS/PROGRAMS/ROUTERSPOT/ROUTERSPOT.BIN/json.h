#ifndef RS_JSON_H
#define RS_JSON_H
#include "routerspot.h"
struct RsJson { const char* p; int error,first; };
int rs_json_begin(struct RsJson*,const char*);
int rs_json_next(struct RsJson*,char*,u32);
int rs_json_read_string(struct RsJson*,char*,u32);
int rs_json_read_number(struct RsJson*,u32*);
#endif
