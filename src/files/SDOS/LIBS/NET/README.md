# SDOS network libraries

## Installed modules

- `/SDOS/LIBS/NET/TCP.LIB`: reusable IPv4 byte-stream client API. Exports
  `tcp_connect`, `tcp_send`, `tcp_recv`, `tcp_close`, `tcp_facade`, `tcp_release`.
- `/SDOS/LIBS/NET/UDP.LIB`: reusable IPv4 datagram API. Exports `udp_open`,
  `udp_send`, `udp_recv`, `udp_close`.
- `/SDOS/LIBS/NET/HTTP/CLIENT.LIB`: HTTP/HTTPS GET, POST and PUT, response structs,
  redirect handling, and GET streaming. Opens TCP.LIB for every transaction.
  The KernelApi passed to BEARSSL.LIB contains TCP.LIB's transport adapter, so
  TLS uses the same owned connection rather than a second TCP implementation.
- `/SDOS/LIBS/NET/HTTP.LIB`: compatibility binary compiled from the same client
  source, retaining the existing exports and response ABI. The old C headers
  forward to the canonical CLIENT.LIB directory.
- HTTP/SERVER.LIB is **not implemented or installed**. There is no placeholder
  library claiming to provide listen/accept or an HTTP server.

All three architectures build real ELF/KLIB binaries from the same C sources.
Normal `build.sh` discovers their `build.conf` files automatically. Rebuild the
kernel and NIC drivers with the libraries: KernelApi gains an append-only
`net_transport` member and drivers gain optional UDP exports.
The original 15-entry NetDriverApi layout is unchanged. UDP uses a separate
version/size-checked table or separately resolved named exports; older custom
drivers safely report UDP unsupported rather than being read beyond their ABI.

## Boundary and limits

TCP.LIB and UDP.LIB provide the application-facing transport API, ownership and
argument checks, not direct hardware access. Kernel `net_dispatch` issues
generation-tagged handles, checks task ownership, pins the selected interface,
and closes sockets before process libraries/memory are freed on exit or kill.
The existing IP/ARP/DHCP/DNS/TCP implementation and bounded UDP queues remain
in the kernel-loaded NIC service libraries. The NICs compile the same shared
`kernel/core/net/net.c` source. This is not a userspace packet stack, independent
per-NIC protocol implementations, or ring-3 memory isolation.

There is currently **one active TCP connection system-wide** and eight UDP
sockets. Another connection fails with `NET_TRANSPORT_BUSY`, including a
nested request in the same process; it never silently resets the live stream.
Legacy kernel TCP calls retain their ABI but are ownership checked too.
Automatic Ethernet/Wi-Fi switching and Wi-Fi disconnect wait until open sockets
are closed. On process termination they are released automatically.

UDP is IPv4 unicast, up to 1472 bytes per datagram (no fragmentation), with four
queued datagrams per socket. Queue overflow drops the newest datagram. Reads
preserve message boundaries; a short buffer returns `NET_TRANSPORT_TRUNCATED`
and the required size without consuming it. Empty datagrams are supported.
DHCP ports, privileged ports below 1024, and the DNS client's 40000-44095 range
cannot be bound. Port zero allocates an ephemeral local port. Broadcast,
multicast, IPv6, listen/accept, and simultaneous TCP streams are not provided.

TCP uses its actual receive-buffer free space as the advertised window, capped
at 16 KiB to leave DMA-ring headroom for headers and GUI scheduling latency.
Draining a zero window triggers a window update; larger updates are
batched rather than ACKing each application read. The receive buffer remains
32 KiB and is now a ring: small reads no longer memmove the remaining backlog.
This does not add a complete congestion-control/retransmission engine.

## Using the APIs

Open the library using `lib_open`, resolve its named exports with
`lib_get_export`, and use the prototypes in `TCP.LIB/tcp.h` or `UDP.LIB/udp.h`.
Initialize `TcpSocket`/`UdpSocket` to zero, keep the supplied KernelApi alive
until close, and close sockets before unloading their library. Handles belong
to their creating process and become invalid after close or exit. No pointers
to application data are retained by the kernel transport.

TCP recv returns 0 for bytes, 1 for EOF, 2 for timeout, or a negative error.
UDP recv returns 0 for a datagram, 2 for timeout, or a negative error. For the
legacy `KernelApi.net_tcp_recv` callback, timeout remains -1 for compatibility.
`tcp_facade` is for synchronous libraries taking a KernelApi: it substitutes
only TCP callbacks, retaining allocator, clock, loader and cooperative receive
callbacks. Exactly one lease is allowed per TCP.LIB instance; call
`tcp_release` before unloading. HTTP does this automatically.

POST/PUT data is transmitted as a body, including Content-Length: 0 for empty
uploads. Content-Range is validated against the body byte count (one `bytes
first-last/total` or `bytes first-last/*` range). PUT preserves its method/body
on 301, 302, 307 and 308; 303 switches to GET and removes upload headers.
Cross-origin redirects discard credentials/custom headers but retain a valid
upload Content-Range. TLS failures do not automatically replay a POST or PUT,
because the server may already have applied it. HTTP clients currently close each connection;
there is no keep-alive pool or speculative POST retry.

## Verification

- `sh tests/net_transport_test.sh`: ownership, stale handles, cleanup, UDP
  packet checksums/demultiplexing/queues, receive-window rules (32/64-bit ASan).
- `sh tests/http_stream_test.sh`: response framing, redirect credentials,
  progressive delivery and TLS transport routing.
- `sh tests/http_client_post_test.sh`: POST body/framing and TLS no-replay.

Hardware Wi-Fi throughput and packet loss require device testing; host tests
cannot establish those properties.
