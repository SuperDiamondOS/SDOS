#ifndef SDOS_SI_GART_H
#define SDOS_SI_GART_H
#include "si_dma.h"
/* The card's page table for memory of the computer (VM context 0). A window of addresses just
   after the card's own memory leads to pages of RAM; what is not mapped leads to a spare page.
   The table lies in the driver's region. Addresses inside the card's memory work as before. */
#define RADEON_GART_PAGES 4096U                    /* 16 MiB */
#define RADEON_GART_READ 0x27U                     /* valid, system, snooped, readable */
#define RADEON_GART_WRITE 0x67U
struct RadeonGart {
    struct RadeonDmaIo io;
    RadeonAddress window;
    unsigned table,spare,saved[16];
    int active;
};
int radeon_gart_start(struct RadeonGart*,const struct RadeonDmaIo*,RadeonAddress base,unsigned table,
                      RadeonAddress first,RadeonAddress end,unsigned spare);
/* count pages from memory on, at this page of the window; memory=0: the spare page. The engines must be idle. */
int radeon_gart_map(struct RadeonGart*,unsigned page,RadeonAddress memory,unsigned count,unsigned flags);
void radeon_gart_stop(struct RadeonGart*);
/* A program that crashed left it on: off again (engines idle). */
void radeon_gart_forget(const struct RadeonDmaIo*);
#endif