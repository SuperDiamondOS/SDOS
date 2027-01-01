#include "ata_disk.h"
#include "disk.h"
#include "disk_driver.h"

#define ATA_CMD_READ_SECTORS 0x20U
#define ATA_CMD_WRITE_SECTORS 0x30U
#define ATA_CMD_CACHE_FLUSH 0xE7U
#define ATA_CMD_IDENTIFY 0xECU
#define ATA_STATUS_BSY 0x80U
#define ATA_STATUS_DF 0x20U
#define ATA_STATUS_DRQ 0x08U
#define ATA_STATUS_ERR 0x01U

struct AtaDisk {
    u16 io_base;
    u16 control_base;
    u8 drive_head;
    u32 sectors; /* that 28-bit LBA reaches, 0: unknown */
};

static struct AtaDisk g_ata_disks[] = {
    {0x1F0, 0x3F6, 0x00, 0},
    {0x1F0, 0x3F6, 0x10, 0},
    {0x170, 0x376, 0x00, 0},
    {0x170, 0x376, 0x10, 0},
    {0x1E8, 0x3EE, 0x00, 0},
    {0x1E8, 0x3EE, 0x10, 0},
    {0x168, 0x36E, 0x00, 0},
    {0x168, 0x36E, 0x10, 0}
};

#ifdef SDOS_ATA_TEST
#include "ata_mock.h"
#else
static inline u8 inb(u16 port) {
    u8 value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline u16 inw(u16 port) {
    u16 value;
    __asm__ volatile ("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline void outb(u16 port, u8 value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline void outw(u16 port, u16 value) {
    __asm__ volatile ("outw %0, %1" : : "a"(value), "Nd"(port));
}

/* A whole sector with one instruction: a virtual machine is left once instead of 256 times. */
static inline void insw(u16 port, void* data, usize count) {
    __asm__ volatile ("rep insw" : "+D"(data), "+c"(count) : "d"(port) : "memory");
}

static inline void outsw(u16 port, const void* data, usize count) {
    __asm__ volatile ("rep outsw" : "+S"(data), "+c"(count) : "d"(port) : "memory");
}
#endif

/* About a microsecond between two looks at a disk that is still busy. A virtual machine
   that only reads the status keeps its host from finishing the transfer. */
static void ata_rest(usize looks) {
#ifndef SDOS_ATA_TEST
    if (looks > 8U) for (u32 i = 0; i < 20U; i++) __asm__ volatile ("pause");
#else
    (void)looks;
#endif
}

static void ata_delay(u16 control_port) {
    (void)inb(control_port);
    (void)inb(control_port);
    (void)inb(control_port);
    (void)inb(control_port);
}

static int ata_identify_present(struct AtaDisk* disk) {
    u8 status;
    usize i;

    outb((u16)(disk->io_base + 6U), (u8)(0xA0U | disk->drive_head));
    ata_delay(disk->control_base);
    status = inb((u16)(disk->io_base + 7U));
    if (status == 0x00U || status == 0xFFU) {
        return 0;
    }

    outb((u16)(disk->io_base + 2U), 0);
    outb((u16)(disk->io_base + 3U), 0);
    outb((u16)(disk->io_base + 4U), 0);
    outb((u16)(disk->io_base + 5U), 0);
    outb((u16)(disk->io_base + 7U), ATA_CMD_IDENTIFY);
    status = inb((u16)(disk->io_base + 7U));
    if (status == 0x00U || status == 0xFFU) {
        return 0;
    }

    for (i = 0; i < 200000U; i++) {
        status = inb((u16)(disk->io_base + 7U));
        if ((status & ATA_STATUS_ERR) != 0U) {
            return 0;
        }
        if ((status & ATA_STATUS_BSY) == 0U &&
            (status & ATA_STATUS_DRQ) != 0U) {
            break;
        }
    }
    if (i >= 200000U) {
        return 0;
    }
    disk->sectors = 0;
    for (i = 0; i < 256U; i++) {
        u16 word = inw(disk->io_base);
        if (i == 60U) disk->sectors = word;
        if (i == 61U) disk->sectors |= (u32)word << 16;
    }
    if (disk->sectors > 0x10000000U) disk->sectors = 0x10000000U;
    ata_delay(disk->control_base);
    return 1;
}

/* Status reads take about a microsecond, less in emulators. A sleeping disk
   needs several seconds to spin up, a busy one may take long as well. */
#define ATA_WAIT 15000000U
/* FLUSH CACHE may legitimately take up to 30 seconds (ATA specification). */
#define ATA_FLUSH_WAIT 30000000U

static int ata_wait_ready(const struct AtaDisk* disk) {
    usize i;

    for (i = 0; i < ATA_WAIT; i++) {
        u8 status = inb((u16)(disk->io_base + 7U));
        if (status == 0x00U || status == 0xFFU) {
            return 0;
        }
        /* ERR describes the previous command and stays set until the next
           command is written, so it must not block issuing one: otherwise a
           single transient error would fail every later transfer (and every
           retry) forever. A device fault is not transient. */
        if ((status & ATA_STATUS_DF) != 0U) {
            return 0;
        }
        if ((status & ATA_STATUS_BSY) == 0U) {
            return 1;
        }
        ata_rest(i);
    }
    return 0;
}

static int ata_wait_drq(const struct AtaDisk* disk) {
    usize i;

    for (i = 0; i < ATA_WAIT; i++) {
        u8 status = inb((u16)(disk->io_base + 7U));
        if (status == 0x00U || status == 0xFFU ||
            (status & (ATA_STATUS_ERR | ATA_STATUS_DF)) != 0U) {
            return 0;
        }
        if ((status & ATA_STATUS_BSY) == 0U &&
            (status & ATA_STATUS_DRQ) != 0U) {
            return 1;
        }
        ata_rest(i);
    }
    return 0;
}

static int ata_wait_idle(const struct AtaDisk* disk, usize limit) {
    usize i;

    /* A write may briefly leave DRQ set before asserting BSY. Do not issue
       CACHE FLUSH until both phases have completed. */
    for (i = 0; i < limit; i++) {
        u8 status = inb((u16)(disk->io_base + 7U));
        if (status == 0x00U || status == 0xFFU ||
            (status & (ATA_STATUS_ERR | ATA_STATUS_DF)) != 0U) {
            return 0;
        }
        if ((status & (ATA_STATUS_BSY | ATA_STATUS_DRQ)) == 0U) {
            return 1;
        }
        ata_rest(i);
    }
    return 0;
}

static int ata_wait_write_complete(const struct AtaDisk* disk) {
    return ata_wait_idle(disk, ATA_WAIT);
}

static int ata_read_many(void* context, u32 lba, u32 count, void* out_sector) {
    struct AtaDisk* disk = (struct AtaDisk*)context;
    u16* words = (u16*)out_sector;
    if (!disk || !out_sector || !count || count > DISK_BATCH_SECTORS ||
        lba >= 0x10000000U || count > 0x10000000U - lba) return 0;

    outb((u16)(disk->io_base + 6U),
         (u8)(0xE0U | disk->drive_head | ((lba >> 24) & 0x0FU)));
    ata_delay(disk->control_base);
    if (!ata_wait_ready(disk)) {
        return 0;
    }
    outb((u16)(disk->io_base + 2U), (u8)count);
    outb((u16)(disk->io_base + 3U), (u8)lba);
    outb((u16)(disk->io_base + 4U), (u8)(lba >> 8));
    outb((u16)(disk->io_base + 5U), (u8)(lba >> 16));
    outb((u16)(disk->io_base + 7U), ATA_CMD_READ_SECTORS);
    for (u32 sector = 0; sector < count; sector++) {
        if (!ata_wait_drq(disk)) return 0;
        insw(disk->io_base, words, 256U);
        words += 256;
        ata_delay(disk->control_base);
    }
    return ata_wait_write_complete(disk);
}

static int ata_flush_cache(const struct AtaDisk* disk) {
    outb((u16)(disk->io_base + 6U), (u8)(0xE0U | disk->drive_head));
    ata_delay(disk->control_base);
    if (!ata_wait_write_complete(disk)) return 0;
    outb((u16)(disk->io_base + 7U), ATA_CMD_CACHE_FLUSH);
    ata_delay(disk->control_base);
    /* No data phase is valid for FLUSH CACHE. BSY clear alone is insufficient. */
    return ata_wait_idle(disk, ATA_FLUSH_WAIT);
}

static int ata_write_many(void* context, u32 lba, u32 count, const void* in_sector) {
    struct AtaDisk* disk = (struct AtaDisk*)context;
    const u16* words = (const u16*)in_sector;
    if (!disk || !in_sector || !count || count > DISK_BATCH_SECTORS ||
        lba >= 0x10000000U || count > 0x10000000U - lba) return 0;

    outb((u16)(disk->io_base + 6U),
         (u8)(0xE0U | disk->drive_head | ((lba >> 24) & 0x0FU)));
    ata_delay(disk->control_base);
    if (!ata_wait_ready(disk)) {
        return 0;
    }
    outb((u16)(disk->io_base + 2U), (u8)count);
    outb((u16)(disk->io_base + 3U), (u8)lba);
    outb((u16)(disk->io_base + 4U), (u8)(lba >> 8));
    outb((u16)(disk->io_base + 5U), (u8)(lba >> 16));
    outb((u16)(disk->io_base + 7U), ATA_CMD_WRITE_SECTORS);
    for (u32 sector = 0; sector < count; sector++) {
        if (!ata_wait_drq(disk)) return 0;
        outsw(disk->io_base, words, 256U);
        words += 256;
        ata_delay(disk->control_base);
    }
    if (!ata_wait_write_complete(disk)) {
        return 0;
    }
    /* Preserve synchronous persistence, but flush once per completed batch
       instead of flushing after each 512-byte data sector. */
    return ata_flush_cache(disk);
}

static int ata_read(void* context, u32 lba, void* out) {
    return ata_read_many(context, lba, 1U, out);
}

static int ata_write(void* context, u32 lba, const void* in) {
    return ata_write_many(context, lba, 1U, in);
}

#ifndef SDOS_DISK_MODULE
usize ata_disk_register_all(void) {
    static const char* names[] = {
        "ATA0-MASTER", "ATA0-SLAVE", "ATA1-MASTER", "ATA1-SLAVE",
        "ATA2-MASTER", "ATA2-SLAVE", "ATA3-MASTER", "ATA3-SLAVE"
    };
    usize i;
    usize found = 0;

    for (i = 0; i < sizeof(g_ata_disks) / sizeof(g_ata_disks[0]); i++) {
        if (ata_identify_present(&g_ata_disks[i])) {
            u32 id = disk_register(names[i], ata_read, ata_write, &g_ata_disks[i]);
            if (id != DISK_ID_INVALID) {
                (void)disk_set_bulk(id, ata_read_many, ata_write_many);
                disk_set_identity(id,DISK_BUS_ATA,(u32)i);
                found++;
            }
        }
    }
    return found;
}
#else
static u32 g_attached;
int ata_disk_flush_impl(u32 location) {
    if(location>=8U||!(g_attached&(1U<<location)))return 0;
    return ata_flush_cache(&g_ata_disks[location]);
}
/* The size found by attach; it asks the disk nothing. */
int disk_media(u32 location,struct DiskMedia* out) {
    if(!out||location>=8U||!(g_attached&(1U<<location)))return 0;
    if(g_ata_disks[location].sectors) {
        out->sectors=g_ata_disks[location].sectors;out->flags|=STORAGE_CAPACITY_KNOWN;
    }
    return 1;
}
static int attach(const struct DiskBinding* b,struct DiskOps* out) {
    if(!b||!out||b->bus!=DISK_BUS_ATA||b->location>=8)return -1;
    struct AtaDisk* disk=&g_ata_disks[b->location];
    if(!ata_identify_present(disk))return -1;
    g_attached|=1U<<b->location;
    *out=(struct DiskOps){ata_read,ata_write,ata_read_many,ata_write_many,disk};return 0;
}
const struct DiskDriver* disk_driver(void) {
    static const struct DiskDriver driver={DISK_DRIVER_ABI,DISK_BUS_ATA,"ATA.LIB",attach};
    return &driver;
}
#endif
