# Streaming responses

This is the compatibility path. New clients should open
`/SDOS/LIBS/NET/HTTP/CLIENT.LIB`; both binaries compile the same implementation,
which uses `/SDOS/LIBS/NET/TCP.LIB` for HTTP and TLS transport. See the parent
NET/README.md for the transport boundary and limits.

`http_request_stream(api, url, headers, follow_redirects, sink, response)` is
an additional GET API. Existing request exports and `HttpResponse` are unchanged.

The sink's `headers` callback receives the final response headers before any
body data. Its `data` callback receives decoded HTTP body fragments while the
request is running, including over verified TLS through BEARSSL.LIB. Callbacks
return zero to continue; nonzero aborts the request. Neither callback may start
another network request (the kernel currently has one TCP connection slot).

The response owns its headers, but not a body allocation. Release it using
`http_response_free` even after an error. `body_length` counts bytes delivered
to the sink; already delivered bytes are not rolled back when a connection
fails. Byte-range consumers must validate Content-Range before accepting data.

Content-Length, chunked transfer encoding, trailers, informational responses,
EOF-delimited bodies and redirects are parsed incrementally. Compressed content
encoding is rejected. Redirects do not deliver intermediate bodies; credentials
are not forwarded across origins. Only the final response headers are retained.
