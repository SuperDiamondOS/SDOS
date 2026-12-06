# BCM4313 station and hotspot driver

Lenovo G510: PCI 14e4:4727, D11 rev24, LCN PHY rev1, OTP-backed board 0x1206.
The driver reads and verifies the programmed OTP/SPROM calibration image; it
never writes OTP. Firmware is loaded from the filesystem. Scanning, association,
WPA2-PSK/CCMP, DHCP/IP and disconnect have worked on the Lenovo. The new HT20
path still needs real-device testing; QEMU does not emulate this radio.

## Rates

`WIFI CONNECT "SSID" "PASSWORD"` attempts WMM and 802.11n HT20 when the AP
advertises compatible capabilities and operating channel. The association
response must also confirm WMM/HT. Rejection or timeout retries legacy mode
once. `--legacy` disables the HT attempt without reflashing.
Passwords, nonces and keys are never included in diagnostic reports.

LCN uses a single 20 MHz stream. This follows the pinned brcmsmac reference:
`mac80211_if.c:ieee_hw_rate_init` sets LCN's receive maximum to 72 Mbps and
`main.c:brcms_c_phytxctl1_calc` uses 20 MHz. HT40/150 Mbps is NOT advertised.
TX uses long GI, as in brcmsmac, up to MCS7/65 Mbps. RX advertises short GI at
20 MHz (MCS7 approximately 72.2 Mbps). These are PHY capabilities, not promised
application throughput or a fixed agreed speed. The AP chooses its own TX rate.

Legacy TX includes CCK 1/2/5.5/11 and OFDM 6/9/12/18/24/36/48/54 Mbps.
HT uses only mutually supported MCS0-7. ACK feedback ramps through the ordered
rate table; failures/retries back down and delay the next probe. Every data
descriptor retains a 1 Mbps firmware fallback. Management/EAPOL stay at 1 Mbps.
OFDM/HT use CTS-to-self for legacy 2.4 GHz protection. No radio power increase,
new channel permission or unverified HT40 register programming is included.

HT data uses QoS TID1/FIFO0 and conservative background contention, no TXOP
bursting or power save. Block ACK setup requests are explicitly declined until
a reorder/BA engine exists; this implementation does not claim AMPDU support.
Complete raw A-MSDUs up to 3839 bytes are authenticated and validated in full
before Ethernet subframes are delivered. Firmware-split DMA aggregates remain
rejected rather than being interpreted as complete authenticated packets.

## Hotspot rates and queues

Hotspot mode negotiates each client's supported legacy rates, WMM and HT20.
It uses the same long-GI MCS0-7 transmit format as station mode, with a separate
ACK-driven rate controller for every association. A slow or failing client
does not lower another client's rate. Management and EAPOL frames remain at
the compatible basic rate; data is no longer fixed at 1 Mbps. The 65 Mbps TX
ceiling is a PHY rate, not a throughput guarantee. No AMPDU/Block ACK engine,
HT40, 5/6 GHz, Wi-Fi 6 or Wi-Fi 7 support is implied.

Up to 64 clients have separate keys, per-TID replay windows, rates and
power-save queues. The RX queue holds 64 Ethernet frames. TX retains its
bounded DMA/backlog ownership and reserved control slots; the kernel router
queues transient downstream congestion for retry rather than immediately
discarding TCP replies. Old-association queued data and late rate feedback
are rejected using generation tags. Polling is bounded to preserve UI/input
responsiveness under load. Queue limits are intentional, not unlimited RAM
growth when a client stops receiving.

RX polling distinguishes an empty DMA ring from a consumed but rejected frame.
Bad FCS, unsupported short control frames and other discarded descriptors count
against the existing 64-descriptor/time budget without hiding valid traffic
behind them until another poll. Full delivery/TX-control queues still stop RX;
no FCS, aggregate, authorization or CCMP validation is relaxed. Regression:
`tests/wifi_ap_rx_progress_test.sh` (sanitized mock plus an old-behavior negative
control). This removes a software starvation cause, not a measured RF limit.

`WIFI HOTSPOT STATUS -o /hotspot-speed.txt` reports each client's current and
maximum TX PHY rate, ACKs, retries, failures and HT20 negotiation, plus separate
driver/router loss and pending-queue counters. This AP performance path is
covered by mocked-radio tests; actual throughput needs a Lenovo hardware test.

## Diagnostics and testing

`WIFI STATUS -o /wifi-fast.txt` includes association mode, mutual TX capability,
current adaptive TX rate, last AP data-frame RX rate, Ethernet byte counts,
retries and failures. RX rate excludes scan beacons. All reads of the hardware
TX-status FIFO use the same collector, including the receive path; the old
receive-side drain lost feedback and could prevent rate increases.

Host tests cover PLCP/PHY headers, HT20/WMM negotiation and fallback, late
status feedback, WPA2/CCMP, encrypted QoS TX/RX, A-MSDU validation and ADDBA
refusal. Run `tests/wifi_ht_test.sh`, `tests/wifi_connection_test.sh`,
`tests/wifi_scan_test.sh`, `tests/wifi_test.sh`, `tests/wifi_kernel_test.sh`
and `tests/wifi_cli_test.sh`. The PHY/radio is simulated; the Lenovo must verify
actual link speed and reliability. The lowest-gain board setup remains in use.
