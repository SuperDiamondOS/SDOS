# TLS Server Library

`/SDOS/LIBS/NET/TLS/SERVER.LIB` exports `tls_server_api()`, a versioned table
defined in `tls_server.h`. It uses BearSSL's record engine, not a blocking socket
adapter. Each context owns its own keys, record buffers and handshake state.
Callers provide allocation and strong entropy; no clock-derived random fallback
or global client-certificate verification override exists.

Supported protocol: TLS 1.2, ECDHE-ECDSA with AES-128-GCM/SHA-256. The certificate
key is P-256. ALPN advertises only HTTP/1.1. Renegotiation is disabled. TLS 1.3,
HTTP/2, session tickets and client certificates are not implemented.
The engine integration follows the [BearSSL record-engine API](https://bearssl.org/api1.html).

The identity API generates a unique key, random serial and self-signed X.509v3
certificate with a numeric IP SAN, digitalSignature, serverAuth and CA=false.
The fixed validity interval is 2020-01-01 through 2049-12-31. This avoids making
first installation depend on an unsynchronized RTC. The certificate is not
publicly trusted: browsers should show a warning until the user explicitly
trusts that identity. Compare the printed SHA-256 certificate fingerprint over
a trusted channel before accepting. Never disable certificate validation globally.

`readdress` keeps the private key but reissues the certificate for a changed
management address. Its certificate fingerprint consequently changes. The
fixed-width persisted identity contains a SHA-256 damage checksum; this is not
an authentication/encryption format. Its file must be protected from untrusted
readers and writers by the caller's filesystem policy. Full validation checks
the checksum and reconstructs the deterministic certificate from the key.

The nonblocking API reports record/application readiness. Receive functions
return the exact number of accepted bytes; callers must retain unconsumed
bytes. Send-record data is consumed by the engine when copied to the caller,
so TCP retransmission must retain its own copy until acknowledgment. There is
no implicit network I/O, timer loop, sleep or socket ownership in this library.

Tests: `tests/routerspot_tls_test.sh` uses the real library against OpenSSL,
with ASan/UBSan wrapper checks, fragmented records, backpressure, malformed
records, reconnects, SAN/trust validation, persistence and independent keys.
`tests/routerspot_tls_browser_test.py` verifies the expected warning and an
explicit test-only exception in Windows Edge. `routerspot_tls_compile_test.py`
links the library freestanding for i686, x86_64, ARMv7 and ARMv6.
