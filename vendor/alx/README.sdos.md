# ALX Hardware Routines

`hw.c`, `hw.h`, and `reg.h` are unmodified files from Linux v6.11:
https://github.com/torvalds/linux/tree/v6.11/drivers/net/ethernet/atheros/alx

Copyright notices and GPL-2.0-or-later terms are retained in each file.
The license text is in `COPYING`. The small `sdos/linux` headers adapt only
the hardware layer, not the Linux networking or PCI subsystem.

SDOS's integration is in `src/files/SDOS/DRIVERS/ETHERNET/QCA8172.LIB`.
It currently matches only PCI 1969:10a0, uses one RX/TX queue, and polls.
Distribute the corresponding source and these notices with the GPL driver.
