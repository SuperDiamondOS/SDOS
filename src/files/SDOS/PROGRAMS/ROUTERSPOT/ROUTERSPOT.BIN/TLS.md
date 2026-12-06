# ROUTERSPOT HTTPS

Both TCP ports 80 and 443 use the existing virtual-endpoint transport. Port 443
feeds the real BearSSL record engine in `/SDOS/LIBS/NET/TLS/SERVER.LIB`; it never
accepts plaintext HTTP. The normal HTTP path remains available for older clients.
No HSTS or forced redirect is sent, so an untrusted local certificate cannot
silently lock users out of HTTP recovery.

ROUTERSPOT creates `tls_identity.hex` under `/home/_system/AppData/routerspot`
on first start, using strong entropy. It contains a private key and certificate,
not a build-time shared identity. It is committed with the existing verified
`.next` / `.prev` rename scheme. A corrupt committed key is not silently
replaced. Resetting ordinary router configuration does not delete the identity.
The system user's home protection must remain enabled for private configuration
files; FAT32 itself offers no protection against physical disk access.

The certificate has an IP SAN for the current portal address. A change of
management address reissues it with the same key and saves it before exposing
the new endpoint. Its SHA-256 fingerprint is printed on the trusted console.
Browsers still warn because the issuer is self-signed; this is genuine encrypted
HTTPS but not publicly authenticated HTTPS until the identity is verified/trusted.

At most four simultaneous TLS contexts fit within the eight TCP clients, with
the existing two-connections-per-peer limit. Handshakes have a 15-second deadline;
normal requests retain the 30-second connection limit. Password KDF work keeps
its separate existing deadline. TLS reads/writes are bounded per poll. TCP owns
retransmission data and advertises zero/reopened receive windows under TLS
backpressure. Reset, timeout, RST, network rebind, and shutdown free/wipe contexts.

## Dispatcher and UI Hooks

- `rs_secure(c)` is true only for a local port-443 connection.
- `rs_host_ok(a,c,host)` accepts the numeric host, with only the scheme's default
  optional port (`:80` or `:443`).
- `rs_origin_ok(a,c,value,is_referer)` requires the connection's exact scheme and
  host. Retain existing CSRF and Fetch-Metadata checks; do not add CORS.
- `rs_cookie_name(c,preauth)` returns HTTP `RS` / `RSP`, or HTTPS `__Host-RS` /
  `__Host-RSPRE`.
- `rs_cookie_header(text,c,preauth,token,age)` adds the complete Set-Cookie line,
  including Secure on HTTPS. Use empty token and age 0 for logout. Auth and
  pre-auth sessions are also bound to their transport; HTTP cannot reuse TLS
  session IDs even when manually supplied.
- CSP allows same-origin external scripts and fetch, but forbids inline scripts.

Kernel integration must allow port 443 wherever `WIFI_VDEV_HTTP_ONLY` currently
allows port 80, in both normal and setup-only ROUTER/NODE virtual gates. It must
not route upstream private traffic around the existing LAN isolation policy.

Main loads the optional `wifi_device_get`, `wifi_device_policy`, and
`wifi_device_restore` exports. Backend start restores saved device policies
after reservations and before starting routing. Stop/reconfigure/cleanup calls
`rs_device_checkpoint(a,1)`.

Build/install dependencies: ROUTERSPOT.BIN and TLS/SERVER.LIB, plus the kernel's
443 gate changes. No BEARSSL.LIB client-library change is needed. ARM compiles,
but the existing `rs_random` fails closed on ARM until secure entropy is added.
