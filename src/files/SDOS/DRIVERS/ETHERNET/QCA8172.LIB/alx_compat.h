#ifndef SDOS_ALX_COMPAT_H
#define SDOS_ALX_COMPAT_H
#include "driver_pci.h"
typedef unsigned long long u64;
#define __iomem
#define __packed __attribute__((packed))
#define BIT(n) (1U<<(n))
typedef u16 __le16;
typedef u32 __le32;
typedef u64 __le64;
typedef u16 __be16;
typedef u32 __be32;
typedef int bool;
typedef usize spinlock_t;
#define true 1
#define false 0
#define NULL ((void*)0)
#define EIO 5
#define EBUSY 16
#define EINVAL 22
#define ETIMEDOUT 110
#define ETH_ALEN 6
#define ETH_HLEN 14
#define ETH_FCS_LEN 4
#define VLAN_HLEN 4
#define ALIGN(x,n) (((x)+(n)-1)&~((n)-1))
#define SPEED_UNKNOWN -1
#define SPEED_10 10
#define SPEED_100 100
#define SPEED_1000 1000
#define DUPLEX_UNKNOWN 255
#define DUPLEX_HALF 0
#define DUPLEX_FULL 1
#define ADVERTISED_10baseT_Half 1U
#define ADVERTISED_10baseT_Full 2U
#define ADVERTISED_100baseT_Half 4U
#define ADVERTISED_100baseT_Full 8U
#define ADVERTISED_1000baseT_Half 16U
#define ADVERTISED_1000baseT_Full 32U
#define ADVERTISED_Autoneg 64U
#define ADVERTISED_Pause (1U<<13)
#define ADVERTISED_Asym_Pause (1U<<14)
#define ADVERTISE_CSMA 1
#define ADVERTISE_PAUSE_CAP 0x400
#define ADVERTISE_PAUSE_ASYM 0x800
#define BMCR_RESET 0x8000
#define BMCR_ANENABLE 0x1000
#define BMCR_ANRESTART 0x200
#define BMCR_SPEED100 0x2000
#define BMCR_FULLDPLX 0x100
#define BMSR_LSTATUS 4
#define MII_BMCR 0
#define MII_BMSR 1
#define MII_PHYSID1 2
#define MII_PHYSID2 3
#define MII_ADVERTISE 4
#define MII_CTRL1000 9
#define MDIO_DEVS1 5
#define MDIO_DEVS2 6
#define PCI_COMMAND 4
#define PCI_COMMAND_IO 1
#define PCI_COMMAND_MEMORY 2
#define PCI_COMMAND_MASTER 4
#define PCI_COMMAND_INTX_DISABLE 0x400
#define PCI_MSIX_ENTRY_SIZE 16
#define PCI_MSIX_ENTRY_VECTOR_CTRL 12
#define PCI_MSIX_ENTRY_CTRL_MASKBIT 1
struct pci_dev { struct DriverPci address; u16 device; u8 revision; int dev; };
struct mdio_if_info { u32 mmds; };
static inline void spin_lock(spinlock_t* l) { __asm__ volatile("pushf; pop %0; cli":"=r"(*l)::"memory"); }
static inline void spin_unlock(spinlock_t* l) { __asm__ volatile("push %0; popf"::"r"(*l):"memory","cc"); }
#define udelay drv_delay_us
#define mdelay(ms) drv_delay_us((ms)*1000U)
#define dev_err(dev,...) ((void)(dev))
static inline void writeb(u8 v,volatile void* p) { *(volatile u8*)p=v; }
static inline void writew(u16 v,volatile void* p) { *(volatile u16*)p=v; }
static inline void writel(u32 v,volatile void* p) { *(volatile u32*)p=v; }
static inline u16 readw(const volatile void* p) { return *(const volatile u16*)p; }
static inline u32 readl(const volatile void* p) { return *(const volatile u32*)p; }
#define cpu_to_be32 __builtin_bswap32
#define be32_to_cpu __builtin_bswap32
#define cpu_to_be16 __builtin_bswap16
#define be16_to_cpu __builtin_bswap16
#define get_unaligned(p) (*(p))
#define put_unaligned(v,p) (*(p)=(v))
static inline int is_valid_ether_addr(const u8* a) { return !(a[0]&1) && (a[0]|a[1]|a[2]|a[3]|a[4]|a[5]); }
static inline void pci_read_config_word(struct pci_dev* d,u8 r,u16* v) { *v=(u16)(drv_pci_read(&d->address,r)>>((r&2)*8)); }
static inline void pci_write_config_word(struct pci_dev* d,u8 r,u16 v) { drv_pci_write16(&d->address,r,(u16)(r==4?v|0x400:v)); }
static inline int pcie_get_readrq(struct pci_dev* d) { u8 c=drv_pci_cap(&d->address,0x10); return c?128<<((drv_pci_read(&d->address,(u8)(c+8))>>12)&7):512; }
static inline void pcie_set_readrq(struct pci_dev* d,int n) {
    u8 c=drv_pci_cap(&d->address,0x10); u16 v; u32 shift=0;
    while(n>128) { shift++; n>>=1; }
    if(c) { pci_read_config_word(d,(u8)(c+8),&v); pci_write_config_word(d,(u8)(c+8),(u16)((v&~0x7000)|(shift<<12))); }
}
static inline u16 ethtool_adv_to_mii_adv_t(u32 a) { return (u16)(((a&15)<<5)|((a&ADVERTISED_Pause)?0x400:0)|((a&ADVERTISED_Asym_Pause)?0x800:0)); }
static inline u16 ethtool_adv_to_mii_ctrl1000_t(u32 a) { return (u16)((a&48)<<4); }
#endif
