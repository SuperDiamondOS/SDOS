#ifndef SDOS_ATA_MOCK_H
#define SDOS_ATA_MOCK_H
static u8 inb(u16 port);
static u16 inw(u16 port);
static void outb(u16 port,u8 value);
static void outw(u16 port,u16 value);
static inline void insw(u16 port,void* data,usize count){u16* at=data;while(count--)*at++=inw(port);}
static inline void outsw(u16 port,const void* data,usize count){const u16* at=data;while(count--)outw(port,*at++);}
#endif
