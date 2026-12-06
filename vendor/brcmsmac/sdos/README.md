# SDOS BCM4313 Receiver Port

`extract_lcn.py` selects 21 functions and the initialization tables from the
pinned Linux v6.11 Broadcom ISC sources. It produces `.inc` build inputs under
`build/vendor/brcmsmac`, without changing upstream source files. `lcn.c` provides
the freestanding MMIO, table and ChipCommon access implementation. Source
digests participate in the normal library build cache.

The initial hardware backend is **receive-only**. `WIFI SCAN` / `WIFI LIST`
load and start firmware, initialize LCN/BCM2064, post 32 bounded receive buffers,
and listen on 2.4 GHz channels 1-13. The scan does not send probe requests,
associate, install encryption keys, or replace the active Ethernet adapter.
The address-match MAC is zeroed to avoid firmware ACKs. TX DMA is disabled.
Transmit gain/power initialization, sample playback and tone-based calibration
are deliberately excluded. No transmit regulatory authorization is inferred
from the OTP country string.

On exit or failure, RX DMA and bus mastering are disabled before resetting D11
and freeing buffers. Changed PCI and ChipCommon state is restored. DMA memory
is quarantined if shutdown cannot be verified. Each wait has a finite bound.
The implementation assumes the existing SDOS identity-mapped kernel heap above
4 MiB; application-private virtual memory must not be passed to DMA.

Hardware validation is still required on the Lenovo: QEMU has no BCM4313 model.
Successful mock tests and a build do not prove RF reception on the laptop.
The Lenovo's second scan reached all channels but received no DMA frames.
The receive path now explicitly enables the MAC/PHY clock interface and exits
LCN deaf mode, normally restored by calibration that this receive-only port
omits. Reports include the hardware radio-disable input, sampled PHY activity,
receive control registers and firmware RX counters before shutdown. A radio
disable assertion aborts the scan; the driver does not override the switch.
`CONNECT` remains unimplemented at hardware/network level. The independently
tested management engine is not equivalent to WPA2 or a usable network link.

Primary references:
- Linux v6.11 `brcmsmac/phy/phy_lcn.c`, `phytbl_lcn.c`, `phy_cmn.c`.
- Linux v6.11 `brcmsmac/main.c`, `d11.h`, `dma.c`, `aiutils.h`.
- [BCMA PMU implementation](https://codebrowser.dev/linux/linux/drivers/bcma/driver_chipcommon_pmu.c.html).

Broadcom ISC copyright and licensing are retained in generated inputs and in
the upstream source tree. SDOS driver glue is GPL-2.0-or-later.
