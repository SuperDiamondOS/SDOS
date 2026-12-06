#ifndef SDOS_BROWSER_COOKIE_H
#define SDOS_BROWSER_COOKIE_H

#include "user_api.h"

int browser_cookies_load(const struct KernelApi* api);
void browser_cookies_shutdown(const struct KernelApi* api);
usize browser_cookies_build_header(const char* url, char* out, usize out_size);
/* Trusted native HTTP(S) document URL only; caller enforces frame/origin and
   SameSite/third-party policy (URL alone supplies no site-for-cookies context).
   The native bridge must reject embedded NULs before passing value as a C string.
   get emits cookie pairs, without Cookie: or CRLF, and never exposes HttpOnly.
   Insufficient space/invalid URL produces an empty string, never a partial pair.
   set: 1 accepted and saved, 0 rejected/no-op, -1 unavailable/persistence failure.
   Without a PSL, JS Domain is restricted to the exact host and remains host-only. */
usize browser_cookies_get_document(const char* url, char* out, usize out_size);
int browser_cookies_set_document(const struct KernelApi* api,
                                 const char* url, const char* value);
int browser_cookies_store_response(const struct KernelApi* api,
                                   const char* fallback_url,
                                   const char* headers,
                                   usize headers_length);

#endif
