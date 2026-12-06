# ROUTERSPOT

Run `ROUTERSPOT` as root/superadmin. Settings live in
`/home/_system/AppData/routerspot/`. The terminal alias is
`/SDOS/TERM/TOOLS/ROUTERSPOT.BIN`.

## Wi-Fi Controls

Wi-Fi settings include hidden SSID and guest isolation. Hidden SSID removes the
name from beacons and answers only matching directed probes; it does not hide
radio traffic or provide encryption. Guest mode applies to the single current
SSID in ROUTER mode: it blocks guest peers, wired LAN devices and private
upstream destinations. DHCP, DNS and the password-protected local management
portal remain available. NODE cannot enable this policy; switching to NODE
clears guest mode. A separate simultaneous guest SSID is not implemented.

Changing a protected network to Open requests confirmation when Save/Next is
clicked. Without JavaScript, the same form retains its values and shows a
confirmation button. The repeated page-wide security banner is removed;
administration guidance is available under the Wi-Fi page's expandable details.

The current BCM4313 implementation supports one 2.4 GHz b/g/n network with Open
or WPA2-Personal/CCMP, including the existing OTP mode. OWE/Enhanced Open,
OWE transition networks, WEP, WPA/TKIP, Enterprise/802.1X and WPA3 are **not
implemented**. They are disabled choices, never insecure fallback aliases.
WEP is obsolete and insecure. 5/6 GHz and newer radio standards require suitable
hardware as well as a driver. The UI does not claim these features work.

Hidden-network configuration changes the hotspot driver ABI to version 3;
rebuild the kernel, BCM4313.LIB, WIFI.LIB, WIFI.BIN and ROUTERSPOT together.
Existing JSON configurations load with hidden SSID and guest mode disabled.

## First Run

The build creates `stock_settings.json` with SSID
`SDOS Router`, a randomly generated 24-character WPA2 password, ROUTER mode,
automatic WAN selection, Wi-Fi enabled, no Ethernet OUTPUTs, and gateway
192.168.8.1/24. ROUTER can start without an upstream internet lease, so the
hotspot-side wizard remains reachable offline. No Ethernet adapter is
automatically made an OUTPUT. The password is generated before flashing, not on
the device, and remains unchanged by a factory reset. See `factory.md` for
manufacturing profiles and the printable SSID/password label. Flashing identical
images onto multiple devices gives them identical stock credentials; use a
separate factory profile for each device when manufacturing.

The compatibility form `ROUTERSPOT "stock SSID" ["stock Wi-Fi password"]` seeds
a new NODE configuration instead; NODE bridges Wi-Fi to an Ethernet uplink after setup. Omit that password
to enter it privately, or explicitly confirm OPEN. Command-line passwords may
be visible in process listings. Arguments never overwrite saved settings.

Join the stock network (or a factory-configured Ethernet OUTPUT) and open the
local portal. No display, console secret or JavaScript is required. The welcome
page leads through separate pages:

1. Create and confirm the password for the fixed `admin` account.
2. Choose NODE or ROUTER mode, unless the factory has locked the mode.
3. Choose Wi-Fi SSID, authentication, password and whether Wi-Fi is enabled.
4. Choose Ethernet INPUT/OUTPUT/OFF roles, unless factory-locked.
5. Review and apply.

Each successful **Next** saves the completed step in `setup.json`, with readback
and a previous committed backup. A restart resumes from the saved step instead
of discarding it. Once an administrator password has been saved, a new setup
session must verify that password to resume. Only its salt/verifier is written
to disk, never the administrator password. Keep untrusted devices off a router
until the first administrator step has been completed.

Invalid entries are shown on the same form, with submitted values retained in
the client-bound session. Password inputs stay password fields. These temporary
form values are not checkpoints and expire with the session. Every form carries
a revision; a duplicate or stale Next/Back returns to the current saved step
instead of applying it twice. Password hashing runs independently of the original
TCP request, with an automatically refreshed progress page, so closing/retrying
that request does not cancel the save or create a second password operation.

The live setup network stays unchanged while these steps are saved, avoiding
disconnects halfway through configuration. **Finish** activates the saved
configuration and restarts the network after three seconds. Reconnect and sign
in as `admin`. Internet access stays blocked until that final activation.
Automatic CSRF cookies remain required, but users never type these tokens.

Until setup completes, ROUTERSPOT requests a kernel-owned setup-only policy.
Both Wi-Fi and configured Ethernet OUTPUT clients can acquire an address and
reach the HTTP setup portal, but routed internet and other IP traffic are
blocked. This policy is specific to ROUTERSPOT's configuration; an ordinary
`WIFI HOTSPOT ENABLE` is unchanged. It is installed before routing starts and
remains active if the portal closes. Old kernels without setup isolation refuse
to start an unconfigured ROUTERSPOT rather than allowing unrestricted access.
This does not isolate direct client-to-client traffic on an external switch.
ROUTERSPOT also claims management of its Wi-Fi/router configuration. Other
processes may read status, but cannot change that configuration or install their
own virtual endpoints while it is managed. Post-setup OTP issuance is explicitly
delegated to superadmins without transferring management. Ownership includes task generation,
not just a reusable PID. An administrator can always use `WIFI HOTSPOT DISABLE`
to stop the network and release control before restarting ROUTERSPOT.

If a compatible Wi-Fi device is unavailable, initialize `stock_settings.json`
with ROUTER, Wi-Fi disabled, one explicitly selected Ethernet OUTPUT, and its MAC
address (see the schema below / `tests/routerspot_guest_prepare.py`). The app
does not guess which cable is safe to expose a DHCP server on.
Factory port IDs with zero MAC bindings are resolved once on first initialization;
later boots use the saved MAC bindings. An unavailable selected port is an error.

## Persistent Files and Reset

- `config.json`: current setup completion, PBKDF2 salt/verifier, Wi-Fi credentials,
  routing mode, gateway, Ethernet roles and adapter MAC bindings.
- `stock_settings.json`: factory/reset configuration. It uses the same strict
  version-1 schema but has setup_complete=0 and zero admin salt/verifier.
- `setup.json`: durable in-progress settings, next `setup_stage`, and monotonic
  `setup_revision`. It is bound to the configuration's device epoch and is never
  used directly as live routing configuration. Partial network combinations may
  exist here while completing the next step; Finish validates the full result.
- `devices/<12-lowercase-MAC-hex-digits>.json`: local label, first/last seen,
  last IP and blocked status. Up to 256 remembered devices, six per UI page.

The serializer uses printable ASCII JSON strings with quote/backslash escaping.
All 16 fields are required: version, setup_complete, kdf_rounds, device_epoch,
router_mode, wan_port, lan_ports, wifi_enabled, address, ssid, wifi_password,
wifi_mode, channel, admin_salt, admin_pbkdf2_sha256, port_macs.
Numeric flags are 0/1; wifi_mode is OPEN=0, PASSWORD=1, OTP=2.
Optional `mode_locked` and `ethernet_locked` numeric flags default to 0 for old
files. Set either to 1 in stock settings to skip that wizard page and enforce
the factory choice in later administration too. Older configuration files remain
readable. Additional administrator slots use `admin1_name`, `admin1_salt`,
`admin1_hash` through `admin7_*`; a present slot requires all three fields.
wan_port is NONE=0, AUTO=4294967295, or a discovery ID 1-8. lan_ports is a bitmask
of IDs minus one. port_macs is 96 hex characters (eight six-byte MAC slots).
The saved MAC, not a potentially reordered discovery ID, chooses each adapter.

Writes go to a temporary `.next` file and are read back before renaming. The
previous committed copy is retained as `.prev`; an interrupted rename can be
recovered. Uncommitted temporary files are never loaded. Invalid configuration
without a valid committed backup fails closed instead of silently resetting.
This is application-level recovery, not a guarantee that FAT32 is power-loss
atomic; keep backups and shut down cleanly.

**Reset to stock** requires an authenticated session, CSRF token and the word
RESET. It removes remembered kernel blocks (restoring them if the reset cannot
be saved), resets admin credentials and network settings, removes remembered
records, and reopens the web setup wizard without a console secret.
A changed device-history epoch makes any undeletable old records inactive.
Reset does not erase or regenerate stock_settings.json. Previous config cleanup
is attempted as well; cleanup failures are reported on the local console.
Reset discards the saved setup checkpoint too; its old epoch cannot resume after
reset even if an old checkpoint backup cannot be deleted.
Reset enables setup-only routing before saving or waiting for network restart.
If the reset cannot be saved, the old policy is restored; if restoration fails,
routing stops rather than allowing a partially reset network.

The Administrators page can add up to seven additional accounts, change any
administrator password, or delete an additional account. All are full ROUTERSPOT
administrators, including device management. The built-in `admin` account cannot
be deleted. Changing a password or deleting an account invalidates its existing
sessions. A reset removes additional accounts and clears the default verifier.

Admin passwords are never saved in plaintext. PBKDF2-HMAC-SHA256 uses a random
128-bit salt and 600,000 rounds. Wi-Fi passwords must be recoverable to restart
the AP; they are stored under the protected system user's home, **not encrypted
at rest**. Anyone with raw access to the FAT32 volume can read those Wi-Fi secrets.

## Routing and Devices

NODE bridges Wi-Fi stations onto the Ethernet uplink's existing LAN. Clients
obtain their addresses, default gateway and DNS from the upstream DHCP server;
SDOS does not run a second DHCP server or NAT their traffic in this mode. NODE
requires an Ethernet uplink: a normal three-address Wi-Fi station connection
cannot transparently carry other stations' MAC addresses. It is not silently
substituted with NAT if bridging is unavailable.

The NODE portal uses SDOS's own upstream IPv4 address, shown in the
`ROUTERSPOT ready:` console message, not the upstream router's address. For
example, if the router is 192.168.8.1 and SDOS gets 192.168.8.244, open
http://192.168.8.244/. While waiting for its management lease the bridge remains
active. On a lease/address change, the portal rebinds and old sessions expire.
Before Finish, even a NODE factory profile keeps its isolated setup network and
blocks forwarding; it joins the upstream LAN only after setup activation.

ROUTER creates an isolated /24 LAN, serves DHCP on selected Ethernet OUTPUTs
and optional Wi-Fi, and uses a single INPUT as internet uplink. With no INPUT
it remains a local network. The portal uses the configured LAN gateway.
Select a private gateway outside the DHCP client pool .100-.163.
Private upstream destinations are filtered by the kernel router.
An adapter is INPUT, OUTPUT or OFF, never both. Wired uplink plus wired clients
requires at least two compatible adapters. The UI lists the kernel's detected
ports; it does not claim support for arbitrary USB Ethernet adapters.
Choose **Automatic uplink**, **Adapter marked INPUT**, or **Local network only**
on the Ethernet form. An all-OFF role list does not erase Automatic selection.
Local-only is a ROUTER option; NODE needs an Ethernet uplink. An explicit INPUT
selection takes priority over Automatic.
Disabling Wi-Fi is accepted only when an available, supported Ethernet OUTPUT
remains configured. This is checked on the server at final setup and on later
settings changes, including forged form submissions. An OUTPUT does not require
an upstream INPUT: Ethernet-only offline setup is supported.

Remembered-device pages permit renaming, blocking/unblocking router access, and
forgetting unblocked records. Online observations are sampled every two seconds.
Writes are coalesced to at most one record per poll and about once per minute
per changing device. First/last-seen timestamps use the RTC (shown as unknown
when unavailable), and are approximate rather than packet-accurate.
Blocking denies router/internet access, not direct traffic through an external
switch. MAC addresses can be spoofed. Blocked records must be unblocked before
forgetting. Unreadable device policy prevents startup rather than losing blocks.

OTP mode is selectable, but OTP generation remains `WIFI HOTSPOT OTP` on the
local superadmin console after setup. Restart does not preserve a one-time
password. Keep console or wired LAN access when selecting OTP-only mode.

## Web Security and Lifecycle

GET / issues an HttpOnly, SameSite=Strict pre-auth cookie plus a separate hidden
CSRF token. Setup and login require both, bound to the client's IP and kernel
lease-generation identity. Temporary wizard sessions expire after ten minutes;
saved `setup.json` steps remain. Successful login/final setup consumes the pre-auth token.
Authenticated sessions use separate 256-bit cookies/CSRF tokens and expire after
ten minutes. Settings, reset, device changes and logout require session CSRF.

An absent or opaque (`null`) Origin header is accepted only with these tokens.
Browsers send `Origin: null` when submitting older `no-referrer` pages; new pages
use `Referrer-Policy: same-origin` so same-origin forms retain their origin.
Explicit foreign Origin/Referer/Fetch-Metadata
headers and nonmatching numeric Hosts (DNS rebinding) are still rejected.
The configured gateway and optional :80 are accepted; foreign ports are not.
Duplicate security/framing headers, transfer encoding and Expect are rejected.
No CORS, remote scripts or external assets are needed by the portal.

This portal is **HTTP, not TLS**. A trusted wired LAN or WPA2-protected hotspot
is required for safe administration. OPEN allows nearby observers to capture
credentials/cookies. Removing the console secret does not encrypt the HTTP link.

Secure randomness currently requires CPUID-advertised x86 RDRAND. ARM builds
compile but fail closed until a secure entropy API is available.
PBKDF2 is sliced into 512-round polling steps. Login is paced globally, limited
to five attempts per client/lease/minute, with one derivation at a time.

Q closes only the portal and wipes app memory, leaving the kernel router active.
Stop it with WIFI HOTSPOT DISABLE before launching ROUTERSPOT again; the app does
not silently take over an already active router. Fatal portal/policy failures
stop routing. A failed virtual-endpoint creation also stops the newly started router.

## Bounds and Tests

Eight TCP clients, at most two per lease, 4 KiB request buffers (2 KiB headers /
2 KiB form body), and 16 KiB response buffers. Large pages are heap allocated.
TCP is a bounded stop-and-wait HTTP endpoint, not a complete general TCP server.
One request per connection; no IPv6, fragmentation, chunked requests or keep-alive.

Scoped tests: `tests/routerspot_test.sh` (32/64-bit ASan/UBSan and PBKDF2 reference),
`tests/routerspot_compile_test.py` (i686, x86_64, ARM virt and Pi compilation),
and `tests/routerspot_kdf_bench.sh`. The parent integration uses
`tests/routerspot_guest_prepare.py` / `tests/routerspot_guest.py` with a disposable
QEMU image and real Ethernet DHCP/HTTP packets. No physical disk is modified.
`tests/routerspot_test.sh --browser-fixture` builds a mock-backed C HTTP fixture;
Windows `tests/routerspot_browser_test.py` clicks its actual forms in headless
Edge, including submissions from an already-open legacy no-referrer page.

NODE coverage is in `tests/node_bridge_test.sh`: packet forwarding, the real
Ethernet stack, dispatch/raw callback wiring, and RTL8139/QCA8172 receive-filter
register tests, with 32/64-bit sanitizers. `tests/node_bridge_regression.sh`
checks the existing NAT, ROUTER, setup-only, virtual endpoint and port APIs.
These use simulated radio/PCI input, not a physical Wi-Fi client.

`tests/wifi_node_bridge_test.sh` additionally runs the actual BCM4313 AP
association, WPA2/CCMP and D11 RX/TX code with mocked hardware. It feeds the
decoded packets into the real NODE bridge and checks management TCP/ARP,
upstream DHCP and forwarding, return radio frames, legacy/QoS/A-MSDU formats,
spoof/replay rejection, and retained ROUTER isolation. This catches AP-side
destination filters that Ethernet-only bridge fixtures cannot exercise.
`tests/node_radio_regression.sh` combines these suites with full radio tests.

On hardware, connect the Ethernet INPUT to an existing router, finish NODE
setup, then reconnect a Wi-Fi client (renew its lease if needed). Its subnet,
gateway and DNS should match the upstream LAN; the upstream DHCP lease table
should show that client's MAC. Use the separate SDOS management IP printed by
ROUTERSPOT for administration. Switching back to ROUTER should instead give the
client an address from SDOS's configured LAN, with SDOS as its gateway.

## Management Pages and Addresses

After sign-in, the overview/sidebar links to Network, Wi-Fi, Ethernet and
Administrators. ROUTER additionally exposes Devices, with six records per page,
local names, current/last IP, online state, access blocking and fixed DHCP
addresses. Invalid device edits stay on the same page with their submitted
values. Each network page saves only its own section, preserving the others.

In NODE, the upstream LAN owns DHCP, device lists, reservations and access policy.
ROUTERSPOT hides the device page, rejects its mutation endpoints, stops recording
new device history and leaves remembered ROUTER policies dormant. Switching back
to ROUTER restores those policies. NODE's portal is its upstream management IP;
ROUTER's portal is its configured LAN gateway (default http://192.168.8.1/).

Reservations are saved as optional `reserved_address` fields in the existing
protected `devices/<MAC>.json` records. Old records without this field still
load. Up to 64 unique reservations may use any host address in the LAN /24,
except the gateway, .0 and .255. Dynamic DHCP skips reserved addresses. An active
lease cannot be silently reassigned: reserve its current address, or disconnect
the device/release its lease before choosing another. Unreserve and unblock a
device before forgetting it. Changing the LAN subnet is rejected while saved
reservations still reference the old subnet.

The kernel reserves eight downstream queue slots for local traffic while a
virtual portal is present. Local replies receive bounded priority (at most four
before a waiting bulk frame), retaining FIFO within each class. This prevents
WAN-first receive polling from starving portal SYN-ACKs under sustained downloads.
The production-radio/MMIO regression reproduces the old starvation with two
polls in the same clock tick, then verifies OPEN and WPA2 recovery after this fix.
