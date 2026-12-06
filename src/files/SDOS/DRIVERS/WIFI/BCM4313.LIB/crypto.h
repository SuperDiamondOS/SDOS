/* SPDX-License-Identifier: ISC */
#ifndef SDOS_WIFI_CRYPTO_H
#define SDOS_WIFI_CRYPTO_H
#include "wifi_driver.h"
typedef unsigned long long u64;
void wifi_wipe(void*,usize);
int wifi_constant_equal(const void*,const void*,usize);
void wifi_hmac_sha1(const u8*,usize,const u8*,usize,u8[20]);
int wifi_pmk(const char*,const u8*,usize,u8[32]);
void wifi_ptk(const u8[32],const u8[6],const u8[6],const u8[32],const u8[32],u8[48]);
/* RFC 3394, 16..504 input bytes, multiple of 8. out has n+8 bytes;
   exact in-place wrapping is supported, other overlap is not. */
int wifi_key_wrap(const u8[16],const u8*,usize,u8*,usize*);
int wifi_key_unwrap(const u8[16],const u8*,usize,u8*,usize*);
int wifi_ccmp_encrypt(const u8[16],u8*,usize*,usize,u64);
int wifi_ccmp_decrypt(const u8[16],u8*,usize*,u64*);
int wifi_random(u8*,usize);
#endif
