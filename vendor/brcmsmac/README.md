# BCM4313 Reference Sources

The hardware report identifies PCI `14e4:4727`, Broadcom BCM4313 rev 1.
This is a SoftMAC part, not a FullMAC adapter with an onboard TCP/IP stack.

`upstream/` contains unmodified Linux v6.11 brcmsmac sources from
https://github.com/torvalds/linux/tree/v6.11/drivers/net/wireless/broadcom/brcm80211/brcmsmac
for the LCN PHY / D11 port. Selected receiver initialization and channel-tuning
functions and tables are compiled into SDOS; see `sdos/README.md`. Their original
per-file license notices are preserved.

`bcma-reference/` contains selected unmodified Linux v6.11 BCMA and SPROM
sources/headers. They are reference material, not compiled. The native SDOS
BCM4313 diagnostic implementation uses the documented register and EROM formats
and is GPL-2.0-or-later. The GPL is installed as SDOS/LICENSES/BCM_GPL.TXT.

Firmware is from the linux-firmware 20221109 tag:
https://kernel.googlesource.com/pub/scm/linux/kernel/git/firmware/linux-firmware/+/refs/tags/20221109/brcm/

- bcm43xx-0.fw SHA256: 4aaa2ba62983d64b65f351908c59062a8a7c99100d190904c0e780d7c30f0dd0
- bcm43xx_hdr-0.fw SHA256: 24668c702e723d2b1caebda047ee975ce16d7edf23788bc447dc12bcaf246b0f

Firmware is distributed byte-for-byte unmodified in
`src/static_files/SDOS/DRIVERS/WIFI/FIRMWARE`. Its complete license is installed
as SDOS/LICENSES/BRCM_FW.TXT. It is intended only for supported Broadcom chips.

## Current Scope

WIFI.BIN discovers driver libraries dynamically. BCM4313.LIB performs a bounded
PCI/ChipCommon/BCMA enumeration, reads the D11 wrapper state, validates external
SPROM CRC and MAC data when present, and validates the real LCN firmware layout.
The reusable 802.11 beacon/probe-response parser extracts SSID, BSSID, channel,
beacon interval, and privacy/WPA/RSN classification with checked IE lengths.

`WIFI TEST` uploads and verifies firmware SRAM. `WIFI SCAN` / `WIFI LIST` now
initialize the LCN receiver, start firmware and RX DMA, and collect beacons.
Scan changes are temporary and the controller is shut down before returning.
This release does NOT associate, authenticate WPA2, or transport IP over Wi-Fi.
Ethernet configuration and USB are untouched. The driver runs only when WIFI
is invoked, not during boot.

Remaining: validate RF reception on hardware, TX calibration/regulatory policy,
transmit DMA, WPA2-PSK/EAPOL/CCMP, and integration with the existing Ethernet/IP
API. Hardware testing is required; QEMU does not emulate BCM4313.

Run `tests/wifi_test.sh` for ASan/UBSan parser tests and malformed-input fuzzing.
