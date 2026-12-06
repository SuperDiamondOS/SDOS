#ifndef SDOS_PASSWORD_H
#define SDOS_PASSWORD_H
#include "types.h"
void password_derive(const char* password,const u8 salt[16],u32 rounds,u8 out[32]);
#endif
