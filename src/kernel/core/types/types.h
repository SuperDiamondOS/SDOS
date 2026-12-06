#ifndef TYPES_H
#define TYPES_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
#ifdef SDOS_X86_64
typedef unsigned long usize;
#else
typedef unsigned int usize;
#endif

#endif
