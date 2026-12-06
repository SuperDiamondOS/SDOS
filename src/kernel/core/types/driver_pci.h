#ifndef SDOS_DRIVER_PCI_H
#define SDOS_DRIVER_PCI_H
#include "types.h"

struct DriverPci { u8 bus, slot, function; u16 device; u8 revision; };
static inline void drv_out8(u16 p, u8 v) { __asm__ volatile("outb %0,%1"::"a"(v),"Nd"(p)); }
static inline u8 drv_in8(u16 p) { u8 v; __asm__ volatile("inb %1,%0":"=a"(v):"Nd"(p)); return v; }
static inline void drv_out32(u16 p, u32 v) { __asm__ volatile("outl %0,%1"::"a"(v),"Nd"(p)); }
static inline u32 drv_in32(u16 p) { u32 v; __asm__ volatile("inl %1,%0":"=a"(v):"Nd"(p)); return v; }
static inline u32 drv_pci_read(const struct DriverPci* d, u8 r) {
    drv_out32(0xcf8, 0x80000000U | ((u32)d->bus<<16) | ((u32)d->slot<<11) | ((u32)d->function<<8) | (r&0xfc));
    return drv_in32(0xcfc);
}
static inline void drv_pci_write(const struct DriverPci* d, u8 r, u32 v) {
    drv_out32(0xcf8, 0x80000000U | ((u32)d->bus<<16) | ((u32)d->slot<<11) | ((u32)d->function<<8) | (r&0xfc));
    drv_out32(0xcfc, v);
}
static inline void drv_pci_write16(const struct DriverPci* d, u8 r, u16 v) {
    u16 p = (u16)(0xcfc + (r&2));
    drv_out32(0xcf8, 0x80000000U | ((u32)d->bus<<16) | ((u32)d->slot<<11) | ((u32)d->function<<8) | (r&0xfc));
    __asm__ volatile("outw %0,%1"::"a"(v),"Nd"(p));
}
static inline u8 drv_pci_cap(const struct DriverPci* d, u8 wanted) {
    u8 p; u32 n;
    if (!(drv_pci_read(d,4)&0x100000U)) return 0;
    p = (u8)(drv_pci_read(d,0x34)&0xfc);
    for (n=0; p>=0x40 && n<48; n++) {
        u32 v=drv_pci_read(d,p);
        if ((u8)v==wanted) return p;
        p=(u8)((v>>8)&0xfc);
    }
    return 0;
}
static inline u32 drv_pci_bar(const struct DriverPci* d, u8 r) {
    u32 v=drv_pci_read(d,r);
    if ((v&1) || v==0xffffffffU) return 0;
    if ((v&6)==4 && drv_pci_read(d,(u8)(r+4))!=0) return 0;
    return v&~15U;
}
static inline void drv_pci_enable(const struct DriverPci* d) {
    u8 p=drv_pci_cap(d,1);
    if (p) {
        u16 v=(u16)drv_pci_read(d,(u8)(p+4));
        drv_pci_write16(d,(u8)(p+4),(u16)(v&~0x8003U));
    }
    /* Polling drivers do not install IRQ handlers. Disable INTx and MSI. */
    p=drv_pci_cap(d,5);
    if (p) drv_pci_write16(d,(u8)(p+2),(u16)((drv_pci_read(d,p)>>16)&~1U));
    p=drv_pci_cap(d,0x11);
    if (p) drv_pci_write16(d,(u8)(p+2),(u16)(((drv_pci_read(d,p)>>16)&~0x8000U)|0x4000U));
    drv_pci_write16(d,4,(u16)(drv_pci_read(d,4)|0x406U));
}
static inline void drv_delay_us(u32 us) {
    u8 old=drv_in8(0x61);
    while (us) {
        u32 part=us>40000U?40000U:us;
        u16 ticks=(u16)((part*1193U+999U)/1000U);
        u32 guard=10000000U;
        drv_out8(0x61,(u8)(old&~3U)); drv_out8(0x43,0xb0);
        drv_out8(0x42,(u8)ticks); drv_out8(0x42,(u8)(ticks>>8));
        drv_out8(0x61,(u8)((old&~2U)|1U));
        while (!(drv_in8(0x61)&0x20U) && guard--) __asm__ volatile("pause");
        us-=part;
    }
    drv_out8(0x61,old);
}
#endif
