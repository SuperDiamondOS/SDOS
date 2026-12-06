#ifndef RS_UI_H
#define RS_UI_H
#include "http.h"

/* Leaves room for HTTP headers inside the bounded 24 KiB response buffer. */
#define RS_UI_CAPACITY 23000U

/* Append-only frame: caller owns allocation, overflow checking and reply.
 * Pass a validated session for the sidebar; path selects its active link. */
void rs_ui_start(const struct RsApp*,struct RsText*,const struct RsSession*,const char* path,const char* title);
void rs_ui_end(struct RsText*);
void rs_page_at(struct RsApp*,struct RsClient*,struct RsSession*,const char* path);
void rs_form_error_at(struct RsApp*,struct RsClient*,struct RsSession*,const struct RsForm*,const char* message,const char* path);

#endif
