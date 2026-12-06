# WIFI.LIB and WIFI HOTSPOT

`/SDOS/LIBS/NET/WIFI.LIB` exports `wifi_connect`, `wifi_status`,
`wifi_disconnect`, `wifi_scan`, and `wifi_hotspot_enable`,
`wifi_hotspot_disable`, `wifi_hotspot_status`, `wifi_hotspot_setpasswd`,
`wifi_hotspot_otp`, `wifi_hotspot_mode`. See `wifi.h` for signatures and
`wifi_lib_*_fn` loader types, distinct from the driver ABI function types.

Every call takes a `const KernelApi*`; no API pointer or process-local service
is retained. The kernel owns the radio service. Pass the current shared ABI
structs and an output capacity of at least `sizeof` the result. Non-OTP
hotspot calls return `WifiHotspotStatus`; OTP returns `WifiHotspotOtp`.
Request copies are wiped before returning. Callers must wipe their own input
credentials and successful OTP results. All export names fit the
24-byte KLIB name field, including its NUL terminator.

Hotspot driver ABI v2 (`WIFI_HOTSPOT_DRIVER_VERSION`) has 64 station slots and
expanded per-client diagnostics (`WifiHotspotClient` is 60 bytes and
`WifiHotspotStatus` is 4156 bytes on both 32- and 64-bit targets).
Rebuild the kernel, driver, library, and CLI
together. The wrapper and CLI require an exact returned result `size` before
interpreting it. A successful call with missing size, or any nonzero mismatched
size, is rejected with `WIFI_HOTSPOT_ABI_MISMATCH` (-108) and the result is
cleared. Errors with no payload retain their original error code. A mutating
operation may already have taken effect before its incompatible reply is rejected.

## Commands

```text
WIFI HOTSPOT ENABLE "SSID" ["PASSWORD"] [-o /report.txt]
WIFI HOTSPOT DISABLE [-o /report.txt]
WIFI HOTSPOT SETPASSWD "PASSWORD" [-o /report.txt]
WIFI HOTSPOT OTP [seconds] [-o /report.txt]
WIFI HOTSPOT MODE OTP|PASSWORD|OPEN [-o /report.txt]
WIFI HOTSPOT STATUS [-o /report.txt]
```

Single or double quotes preserve spaces. Escape the enclosing quote or a
backslash with a backslash inside quoted tokens. SSIDs are 1..32 bytes;
passwords are 8..63 printable ASCII characters or exactly 64 hex digits.
An omitted ENABLE password selects OPEN, with an explicit no-encryption
warning. SETPASSWD configures the normal password without changing mode.
MODE PASSWORD requires an already configured password. PASSWORD accepts the
normal password plus an available single-use OTP; OTP mode accepts only the
OTP. OPEN provides no encryption, regardless of stored credentials.

OTP defaults to 300 seconds; explicit lifetimes must be 1..86400 seconds.
Generating an OTP does not change mode. The generated credential is displayed
separately on the console, never added to the `-o` report or STATUS output.
Reports include bounded diagnostic Stage text, including on failure; kernel
and driver Stage strings must remain non-secret metadata. Command-line input
and console capture/history are outside the library's secret-wiping scope.

## Hardware Validation

Connect Ethernet and obtain an IPv4 lease (for example, run `NET PING 8.8.8.8`).
Disconnect the BCM4313's existing Wi-Fi client connection, then run:

```text
WIFI DISCONNECT
WIFI HOTSPOT ENABLE "SDOS Test" "testpass123"
WIFI HOTSPOT OTP
WIFI HOTSPOT STATUS -o /hotspot.txt
```

Join `SDOS Test` from a second device, using either password. The normal
password can be reused; an OTP admits one device and is consumed only after
its WPA2 handshake finishes. Expiry blocks new OTP authentication, not an
already established session. Generating another OTP replaces the unused one.
`MODE OTP` excludes the normal password. `MODE PASSWORD` restores both kinds
of credentials. `MODE OPEN` disables encryption. Mode/password changes
disconnect current clients so old sessions cannot bypass the new policy.

The router provides DHCP on `192.168.137.0/24` with gateway `192.168.137.1`,
isolates clients from each other, and translates IPv4 TCP, UDP and ping traffic
through the default uplink. An overlapping uplink subnet is rejected. Disable
with `WIFI HOTSPOT DISABLE` before returning the radio to client mode. Mutating
hotspot operations require the superadmin group; status is non-secret.

## Current Limits

- The AP rate-control target is per-client adaptation up to 65000 kbps for
  one-stream HT20 TX, or 54000 kbps for legacy OFDM. These are PHY capability
  ceilings, not promised or measured TCP/UDP throughput. Existing Wi-Fi client
  adaptive-rate behavior and diagnostics are unchanged.
- The public ABI provides 64 client slots. This is a configured capacity, not
  a validated 64-client hardware load. A single radio cannot run STA and AP
  simultaneously; disconnect its client connection before enabling a hotspot.
- BCM4313 is a 2.4 GHz 802.11b/g/n device. This work does not provide Wi-Fi 7,
  6 GHz, or a 65 Mbps measured-throughput guarantee.
- A usable separate uplink is required for forwarding.
- Secure modes use WPA2-PSK/CCMP and require hardware entropy. WPA3, PMF,
  IPv6 forwarding, IP fragmentation, and periodic group-key rotation are not
  implemented. Group/broadcast traffic is converted to protected unicast.
- An earlier hardware run reportedly achieved about 0.2 Mbps before a speed
  test stalled. The revised AP rate control and 64-client capacity remain
  under integration and require new hardware testing; host tests and package
  builds do not establish speed, stability, or interoperability.

The retained `hardware-reports/hotspot/hotspot-speed-2026-11-25.txt` report
shows an active OPEN AP, one client, a ready uplink, RX 24535, TX 14827, and
10561 aggregate drops with no error reported. That aggregate cannot distinguish
radio/driver drops from router policy, queue, or forwarding failures; use the
v2 split diagnostics below when reproducing the stall.

## Status Diagnostics

STATUS reports each active slot's session ID, current TX PHY rate and negotiated
maximum in kbps, HT20/legacy flag, ACKed data-frame count, retry attempts, and
failed data-frame count. Zero rate means not reported. The bounded 32 KiB report
buffer accommodates all 64 clients, including sparse slots, without logging
passwords or OTP values.

`driver_dropped` contains driver-only losses. `rx_dropped` counts rejected or
dropped RX packets; `rx_queue_dropped` and `tx_queue_dropped` identify software
queue drops. These overlap the driver total, so do not add them together.
`tx_busy` counts driver backpressure events; `tx_acked`, `tx_retries`, and
`tx_failed` summarize data TX outcomes. `tx_pending` counts software/power-save
queued frames plus in-flight DMA; `rx_pending` counts decoded Ethernet frames
waiting for routing.

Router losses are reported separately as `router_dropped_malformed`,
`router_dropped_policy`, `router_dropped_full`, and `router_dropped_expired`.
`router_tx_errors` reports forwarding errors, `router_tx_busy` counts upstream
`NET_ROUTE_AGAIN` events, and `router_pending` counts packets awaiting upstream
plus downstream retry. `router_downstream_pending` isolates the router-to-Wi-Fi
backlog. `router_downstream_busy` counts rejected downstream send attempts and
`router_downstream_retries` counts poll retry attempts. Downstream queue losses
are `router_downstream_expired` and `router_downstream_full`; these are subsets
of the corresponding router-wide drop counters, not additional losses.
Cumulative counters wrap at 32 bits; pending counts are gauges.
Compare before/after reports around a controlled transfer: PHY rate alone
cannot identify queue starvation, retry loss, or measured uplink throughput.

Host regression tests: `sh tests/wifi_public_test.sh` and
`sh tests/wifi_cli_test.sh`. Isolated package/export verification:
`python3 tests/wifi_public_build_test.py`. None builds or installs the full OS.

## Virtual Hotspot Devices

Additional exports: `wifi_vdev_create`, `wifi_vdev_recv`, `wifi_vdev_send`,
`wifi_vdev_close`, `wifi_vdev_status`. Types and ownership rules are in
`KERNEL.LIB/wifi_vdev.h`, included by `wifi.h`.

These are application-owned IPv4 aliases on the hotspot side, not new radios
or interfaces on the upstream network. An authorized client must first obtain
a hotspot DHCP lease. Matching packets are intercepted before NAT and copied
to a bounded receive queue. The application implements its protocol and replies
with complete, checksummed IPv4 packets. The kernel checks the alias source,
client destination, and `peer` lease token before accepting replies. No process
function pointers or borrowed packet buffers are retained.

Creation requires a superadmin account. Devices are tied to the creating process
and generation; another process cannot use the handle. Exit/kill or hotspot
shutdown removes them. Close an old alias before replacing it; a duplicate
address is rejected rather than silently hijacking another application.
There are eight device slots and sixteen MTU-sized receive packets per slot.

`flags=0` shadows all supported IPv4 protocols for the alias.
`WIFI_VDEV_HTTP_ONLY` shadows TCP ports 80 and 443. This is useful for a local
HTTP/HTTPS settings page when the upstream router/DNS resolver also
uses that IP: DNS and other upstream ports remain usable. Addresses inside
the hotspot's own DHCP subnet are reserved and cannot be replaced.

`recv` returns 0 for a packet, 1 for empty, or a negative error. Echo its
`peer` field in replies; it prevents delivery to a different client after an
address is reused. `send` returns 0 after copying/accepting the packet or
`WIFI_HOTSPOT_BUSY` if the caller should retry. Calls never wait, so long-running
services must yield between bounded batches. No upstream port forwarding is
created. HTTP itself is not encrypted; prefer a password-protected WPA2 hotspot
for local administration, and do not reuse a sensitive external password.

Tests: `tests/hotspot_virtual_test.sh`, `tests/wifi_virtual_public_test.sh`,
and `tests/wifi_hotspot_service_test.sh` cover isolation, stale handles/leases,
ownership, queue limits and callback-free process teardown.

## ROUTER Address Reservations

`wifi_router_reserve(api, &table)` atomically replaces the MAC-to-IPv4 table
described by `WifiRouterReservations` in `wifi_router.h`. Up to 64 reservations
are supported; count zero clears the policy. A configured ROUTER accepts the
table before start or while running. The kernel copies it, enforces superadmin
and managed-owner permissions, and checks conflicts with active leases.
Addresses must be unique within the configured /24, excluding its gateway,
network and broadcast addresses. They may be outside the .100-.163 dynamic pool.
Changing an active client's address requires releasing that lease first;
reserving its current address does not interrupt it. Removing a reservation
does not forcibly end the current lease.

ROUTERSPOT persists reservations in its protected per-device JSON records.
NODE does not use these records to manage upstream devices, reserve addresses,
or apply access blocks. Its upstream LAN owns those policies.

## Device Traffic Policies

`wifi_device_get(api, index, &info, sizeof(info))` enumerates 64 stable accounting
slots; return 1 means no record at that index. Queries require superadmin.
`wifi_device_policy(api, &policy)` and `wifi_device_restore(api, &usage)` also
require the managed ROUTER owner. The pointer-free structures in `wifi_policy.h`
have identical layouts on i686, x86_64 and ARM32. NODE does not enforce these
local-LAN policies.

Policies select no quota, combined upload/download, or separate direction caps.
Caps are 64-bit byte counts; zero in an enabled direction blocks that direction.
Periods are calendar hour/day/week/month, fixed custom intervals with an epoch
anchor, or rolling intervals. Times are seconds since 2000-01-01; weeks start
Monday. Rolling windows use conservative buckets (the query reports resolution),
so bytes can remain charged for up to one extra bucket interval. Invalid/stale
RTC samples block quota-limited forwarding rather than granting fresh allowance.

Rates are decimal kbit/s, zero unlimited. Priority 0/1/2 means low/normal/high,
with weighted scheduling, not a guarantee of radio bandwidth. Accounting counts
accepted forwarded IPv4 bytes including headers; local DHCP, ARP and portal
traffic are exempt. Reconnecting does not reset usage. Restore operations only
increase live counters; rolling checkpoints are conservatively retained for a
whole interval. ROUTERSPOT periodically checkpoints to disk, so abrupt power loss
can lose traffic since the last completed checkpoint.

Hostname, DHCP vendor/options and initial TTL are untrusted observations, not
proof of operating system or identity. MAC addresses can be spoofed. A full
64-record table returns a capacity error rather than silently evicting a policy.
