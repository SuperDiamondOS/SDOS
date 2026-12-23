#ifndef SDOS_SI_CLOCK_H
#define SDOS_SI_CLOCK_H
#include "si_dma.h"
#define RADEON_CLOCK_SAFE 300U      /* what the card's BIOS starts with */
#define RADEON_CLOCK_HOT 90U        /* degrees C: back to the safe speed */
#define RADEON_CLOCK_NOT_A_SPEED (-40)
#define RADEON_CLOCK_OTHER_CARD (-41)
#define RADEON_CLOCK_BUSY (-42)
#define RADEON_CLOCK_NO_LOCK (-43)
unsigned radeon_clock_now(const struct RadeonDmaIo* io);          /* MHz, 0 = not one of ours */
unsigned radeon_clock_temperature(const struct RadeonDmaIo* io);
/* The card must have nothing to do. Speeds: 300, 400, 650; the voltage is never changed. */
int radeon_clock_set(const struct RadeonDmaIo* io,unsigned mhz);
#endif
