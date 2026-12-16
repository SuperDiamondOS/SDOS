# Browser

Built from the same sources for i686 and x86_64. Start with `BROWSER` in the
terminal or `B` in the GUI launcher. Native x64 includes HTTP, verified HTTPS,
the CA store, PNG/JPEG, MP4/H.264, AAC-LC/MP3, and HDA/SB16 libraries.
Both architectures use the same streaming and playback implementation.

## Page Tabs

The browser has up to eight real tabs in one window. Click a tab title to
switch, its `x` to close, or `+` to open a blank tab. Ctrl+T opens, Ctrl+W
closes, Ctrl+Tab selects the next tab, and Ctrl+Shift+Tab selects the previous
tab. Closing the final tab closes the window. The strip `<`/`>` buttons and
Alt+Left/Right traverse that tab's 24-entry URL history. History reloads GET
URLs; it is not a page cache and does not replay POST bodies.

Switching tabs retains the DOM, edited controls, scroll, address draft, CSS,
JS heap, canvases, frames, workers, DevTools, and request queues. Inactive tabs
do not execute JS or poll requests; pending transports can expire, and timers
become eligible on return. Native media pauses at its current position and
must be resumed explicitly. Codec handles remain pinned until all tabs close;
decoder and picture buffers are per media handle, with no concurrent decoding.
Cookies and local storage remain shared by origin. Session storage is isolated
by tab and origin and discarded when that tab closes. File/opaque-origin
storage restrictions remain unchanged.

QUICKJS.LIB's kernel cache is per process, not per tab. The browser therefore
privately relocates the fixed installed runtime for each scripted page, using
the same ELF/KLIB model and executable-heap assumptions as the kernel loader.
No page controls the module path, exports, allocator or kernel API. Runtime
images, page buffers and tab histories are heap-owned, not arrays in the fixed
i686 application slot. New-tab allocation failure leaves existing tabs intact.
Only the outer event loop transfers the active native state; callbacks and
cooperative I/O never switch owners while on their stacks.

Focused tests and offline guest instructions are in `tests/browser_tabs_test.sh`,
`tests/browser_tabs_compile.sh`, and `tests/browser_tabs_smoke.md`.

## Extensions and Chromulator

`browser_extensions.h` defines a compiled-in extension API (request-header,
TLS-profile, navigator-script and page-loaded hooks). Open `about:extensions`
(or press Ctrl+Shift+E) to enable/disable extensions; the state is saved in
`~/.AppData/SDOS/browser/EXTENS.CFG` (`id=0|1` lines).

The built-in **Chromulator** extension (enabled by default) presents the
browser as desktop Linux Chromium; the version is the single constant
`CHROMULATOR_MAJOR` in `browser_ext_chromulator.h`. It sends Chromium's UA,
`sec-ch-ua*` client hints and `Sec-Fetch-*` (HTTPS/localhost only),
per-destination `Accept` values, strict-origin-when-cross-origin `Referer`, and
Chromium header order, over HTTP/1.1. Deliberate deviations: `Accept-Encoding:
identity` (no content decoders), `Connection: close`, ALPN `http/1.1` only.
Its TLS ClientHello (built by `BEARSSL.LIB/tls_client_profile.h`) has
Chromium's cipher list/order with GREASE (JA4 cipher hash `8daaf6152771`, as
Chromium), GREASE extensions/groups/versions, permuted extensions, key_share,
supported_versions (TLS 1.2 only), compress_certificate, ALPS, ECH GREASE and
BoringSSL padding. It cannot send extended_master_secret, session_ticket,
status_request or SCT (servers answer them and BearSSL cannot process the
answers), and remains TLS 1.2, so JA4 is `t12d1513h1_...` rather than
Chromium's `t13d1516h2_...`. CURL.BIN and other callers are unchanged.

## DevTools shortcuts

With the browser window focused, press `Ctrl+F12` to open or close the panel,
including on pages without scripts. If your keyboard does not deliver F12,
hold either `Ctrl` key and press `F`, top-row `1`, then top-row `2` within
less than two seconds total; you may release each letter/digit between presses.
Alternatively, hold `Ctrl` and overlap `F` + `1` + `2` in any order. Release
all shortcut keys before toggling again; holding a key does not repeatedly toggle.
The timed sequence requires the uptime clock; the overlapping chord does not.

These Ctrl prefixes are reserved and consumed even if you do not complete the
sequence. Window focus loss or navigation cancels a partial shortcut. Opening
DevTools releases held game/page keys so they do not remain stuck. Click
Console/Network or press `Tab` to switch tabs. The panel's `X` or `Esc` closes
only DevTools, not the browser. While the panel is open, keyboard input goes
to it rather than the page. This alternative does not change laptop Fn/media-key
mapping or guarantee immediate input service during a long-running load.

- **Console:** type JavaScript and press `Enter` to evaluate it in the current
  page's global context; results, errors and page console messages appear above
  the prompt. This is real page code and can change page state. Use Left/Right,
  Home/End, Backspace/Delete to edit, Up/Down for command history, and
  PageUp/PageDown or the on-panel arrows to scroll output. Long output wraps;
  the prompt scrolls horizontally to keep the cursor visible.
- **Network:** click a request or use Up/Down to select it; PageUp/PageDown and
  Home/End move through the list. Details show the stored URL, HTTP status,
  error, received bytes and elapsed milliseconds. Left/Right or the detail
  arrows scroll wrapped details. Pending transfers update their byte counts.

Image decodes taking at least 250 ms also emit a Console timing entry, separate
from their Network transfer time. Loading remains cooperative, not a parallel
network worker: DNS/connect, some codecs and page JavaScript can still delay UI
service. These diagnostics do not imply that long loads are fully eliminated.

Storage is bounded: 64 console entries, 64 request records and 16 history
commands, with oldest entries evicted. Console text, commands and URLs hold at
most 511 bytes each; error text holds 159 bytes. Records remain in memory across
panel closes and page changes, but are discarded on browser exit, never saved
as logs. Network records omit headers/bodies and strip URL username/password
userinfo; URL query tokens remain visible. Console output may contain whatever
the page prints, so inspect it before sharing screenshots.

## Network thread

On x86 (i686 and x86_64) page `fetch()`/XHR traffic runs on a separate kernel
thread (`browser_net_thread.h`, `KernelApi.thread_create`), so a slow server,
a TLS handshake or a large download never blocks the event loop, painting or
input; `await fetch(...)` simply resolves when the worker finishes. The event
loop still builds the request (headers, cookies, Origin, Content-Type; the
same-origin rules below still apply) and handles redirects and retries; the worker opens its own
`HTTP/CLIENT.LIB` and performs one request at a time from a 16-entry queue,
exiting after 250 ms idle. If no thread can be created the browser falls back
to the previous in-loop asynchronous client.

## Web Serial

`navigator.serial` implements the Web Serial API on top of SDOS USB serial
(`/SDOS/LIBS/USB/SERIAL.LIB`: FTDI, CP210x, CH340, PL2303, CDC-ACM):

```js
const port = await navigator.serial.requestPort({filters: [{usbVendorId: 0x0403}]});
await port.open({baudRate: 115200});
const writer = port.writable.getWriter();
await writer.write(new TextEncoder().encode("hello\r\n"));
const reader = port.readable.getReader();
const {value} = await reader.read();      // Uint8Array
```

`requestPort` shows a native chooser over the page (mouse, or Up/Down + Enter,
Esc cancels). A granted port stays available to `getPorts()` for that page
until it is reloaded or `port.forget()` is called. Supported: `open` (8N1,
`baudRate`), `close`, `getInfo`, `setSignals`/`getSignals` (best effort),
`readable` (getReader, pipeTo, async iteration), `writable` (getWriter), the
`disconnect` event. WebUSB is not implemented.

## Script fetch limits

`fetch()` supports GET, POST and PUT. Request bodies can be strings (including JSON
created with `JSON.stringify`), `ArrayBuffer`, any typed-array/DataView slice,
or `URLSearchParams`. Strings default to `text/plain;charset=UTF-8`; form
parameters use `application/x-www-form-urlencoded;charset=UTF-8`. Set
`Content-Type: application/json` explicitly for a JSON API. The native client
defaults untyped nonempty binary bodies to `application/octet-stream`.
HEAD and other methods are explicitly rejected. PUT requires the canonical
`HTTP/CLIENT.LIB`; older `HTTP.LIB` fallbacks may silently change its method.
HTTP(S) requests and redirects must stay on the page's origin; CORS is not
implemented. Local-file pages can fetch file URLs, but remote pages cannot.
POST/PUT to file URLs is not allowed. Default HTTP/HTTPS ports compare as the same
origin; userinfo, malformed ports and request-line injection are rejected.

The forwarded request-header allowlist is `Range`, `Accept`, `Accept-Language`,
`If-None-Match`, `If-Modified-Since`, `Cache-Control`, `Pragma`, `Content-Type` and
`Content-Range`. Values must be
ASCII and the serialized headers must total less than 2048 bytes. Scripts cannot
supply `Cookie` or `Authorization`; normal browser cookie handling still applies.
`credentials: "omit"` disables both sending and storing cookies; `same-origin`
(default) and `include` retain the same-origin restriction. `redirect: "follow"`
(default) and `"error"` are supported; manual redirects and AbortSignal are not.
`mode: "cors"` does not grant cross-origin access; no-cors is rejected.

301/302/303 change POST into GET; only 303 changes PUT into GET. Converting to
GET discards the body, Content-Type and Content-Range. 307/308 preserve them.
The browser resolves and validates the destination before sending
any redirected request, including cookies or body. A 401/403 server response is
a resolved Response with `ok === false`, not a transport failure. Actual save
persistence still requires a server-authorized session. Do not treat `pooperman`
as invalid: the live API accepted it during testing and reported a write.
These method transitions follow the [Fetch redirect algorithm](https://fetch.spec.whatwg.org/#http-redirect-fetch),
with a deliberately stricter same-origin policy until CORS is implemented.
The SDBall `SDGames.saves.write()` SDK uses PUT with Content-Range and a binary
body. Reads use GET with Range. The local oracle test executes the captured SDK
unchanged and verifies offset writes, overlapping writes, embedded NUL bytes,
typed-array slices, exact reads, empty operations and server-denied requests.

Bodies are copied into native queue-owned memory before `fetch` returns; later
changes to a typed array cannot change the queued request. The limit is 1 MiB
per body and 8 MiB for all queued/active bodies. Completion, failure, navigation
and browser exit release the copies. Empty POST/PUT include Content-Length: 0.
The client loads `/SDOS/LIBS/NET/HTTP/CLIENT.LIB` first, then the legacy
`/SDOS/LIBS/NET/HTTP.LIB` if the new path is absent or unusable.

Responses are buffered, not exposed as JavaScript streams, with a 16 MiB limit
per resource and possible earlier allocation failure. URLs must fit in 511 bytes;
the shared script/image queue holds at most 128 pending requests. Redirect chains
are limited to eight HTTP attempts. `Range` is forwarded, but a server that
ignores it can still hit the resource limit. This is a subset of Fetch, not full
web-platform compatibility or proof that a site's save API works.
Legacy buffered POST transport also caps any individual temporary allocation at
32 MiB (geometric receive-buffer growth); GET responses still use bounded sinks.

`tests/browser_post_test.sh` exercises the real QuickJS Promise API, native
browser queue and HTTP client against a localhost-only server: exact JSON/binary
bodies and headers, redirects, unsafe header/origin rejection, queue limits,
owned-copy cleanup, transport errors, SDK PUT/Range writes and a dummy 401 response.
The captured SDK is read from `build/tests/web/sdgame-api.js`. It never sends
an authenticated cloud-save request.
`node tests/browser_fetch_binding_test.cjs` is a smaller host-JS binding check;
it does not replace the native QuickJS/transport test above.
The separate opt-in `node tests/browser_sdk_denial_probe.cjs --remote-dummy`
sends only a read-only GET/Range request with a freshly generated invalid token,
with redirects disabled. It checks denial, not persistence or guest networking.

## Video playback from RAM

Clicking Play prebuffers 30 seconds of both MP4 tracks (or the entire video
when shorter), then continues downloading while playback runs. A progress
bar overlays the poster/video; the status line shows bytes received. HTTP Range,
servers returning a complete 200 response, chunked bodies, HTTPS, and file URLs
are supported. HTTP.LIB still streams incoming bytes to RAM so progress updates
do not have to wait for a complete HTTP response.

Downloaded compressed bytes remain resident for playback, replay and seeking.
No played pages are evicted and tail-metadata jumps do not discard the beginning.
The retained-video budget is currently 256 MiB; larger resources are still
limited by this budget and available RAM, including on x86_64.
Memory is released on page changes/exit and on fatal transfer errors.

PCM is queued ahead, but video rendering is not gated on reaching a particular
audio queue size. Software H.264 decode can still drop late frames on a slow
CPU. H.264 decoding is software decoding, not GPU video acceleration.

Tests: `tests/browser_ram_test.sh`, `tests/browser_playback_test.sh`, and
`tests/browser_playback_smoke.ps1 -DurationSeconds 60 ...`. Use `-Native64`
for the relocated ELF64 browser and generate its test layout with
`ARCH=x86_64 sh tests/browser_playback_test.sh` first.

## JavaScript game geometry milestone (2026-11-15)

This is the existing SDOS browser with QuickJS, not Ladybird or NetSurf, and
not a complete modern web engine. The production changes in this milestone
are confined to `main.c` and `browser_script.h`; QuickJS and `WEB.JS` are
unchanged.

- Canvas CSS `object-fit` supports fill, contain, cover, none, and scale-down,
  centered in the existing CSS box. Contain preserves the game's aspect ratio
  instead of stretching the bitmap; cover/none are clipped to the box.
- DOM rectangle reads flush pending layout, include right/bottom, and report
  signed viewport coordinates. Pointer hit testing uses the same coordinates.
- Fixed-position targets remain anchored while the document scrolls. Canvas
  content inside an overlay is painted with that overlay, after its background.

The target SDBall script's `pointerToGame` uses centered contain scaling, so
its pointer calculation now agrees with displayed game pixels. Geometry is
based on [CSSOM View](https://www.w3.org/TR/cssom-view/) and centered replaced
content on [CSS Images 3](https://www.w3.org/TR/css-images-3/#the-object-fit).
This does not implement general CSS transforms, custom object-position, or
the full CSS box/stacking-context model.

### Verification

Run in WSL from the repository root:

```sh
sh tests/browser_geometry_test.sh
sh tests/browser_geometry_test.sh '/mnt/e/SDPython/SDWeb/services/games/games_in_dev/SDBall School Invasion'
python3 tests/browser_geometry_build.py
```

The focused test links real QuickJS, browser DOM/layout, canvas rasterization,
and native event dispatch with AddressSanitizer/UndefinedBehaviorSanitizer.
It checks actual output pixels, the game's contain coordinate calculation,
same-task mutation/geometry reads, scroll, fixed targets, and fit modes.
Existing `browser_layout_test.sh`, `browser_keyboard_test.sh`, and
`web_test.sh` also passed.

The optional local-game mode reads the unmodified `index.html`, `styles.css`,
`js/game.js`, and assets. It uses actual PNG/JPEG decoders and local resource
callbacks, not replacement game code. On the checked game.js SHA-256
`7a7f90be6b6d9b58cb0f01d81bf00e9841ccb8211ea3c758ca69ca22753444ac`,
it processed 110 resource requests, reached the menu, selected levels through
native pointer hit testing, entered the auditorium using the game's own QA
preview API, and verified right-arrow movement over 20 animation frames.
The captured 1280x720 game canvas had 901,340 pixels different from its first
pixel. No remote session or save API was invoked; the game's own temporary
progress fallback was used. Resource completion does not imply every asset
format decoded successfully.

The exact authorized live URL was separately checked with its session query.
It serves a different, 541,846-byte game script (SHA-256
`d50f2c8956ffa81dbb692615185bc0d4cceb1b05fa6ac0a83f077c21c0c99457`).
The bounded `browser_target_fetch.py` helper captured the actual HTML, CSS,
SDK, script, and assets from `http://id_1.sdgames.alexidians.com` with GET only.
Its manifest records HTTP statuses, sizes and hashes without the session token;
the retained snapshot contains 110 responses and 74,857,184 bytes. The save
response exceeded 16 MiB without Range and is recorded as a transport failure,
matching the browser's resource limit, not a fake successful save response.

Replaying those actual responses with the original page URL, SDK and game
through native QuickJS/DOM/canvas passed: 107 runtime requests, native menu
click, auditorium preview, 20 animation frames, and right-arrow movement.
The game used its real save-failure fallback. The canvas capture is from this
served revision. This is more than an HTTP-success check, but does not exercise
the guest HTTP driver or prove guest responsiveness/performance.

```sh
# Explicit network snapshot, at most 96 MiB retained and 16 MiB per resource.
python3 tests/browser_target_fetch.py "$AUTHORIZED_GAME_URL"
sh tests/browser_geometry_test.sh "$PWD/build/tests/browser-geometry/live-target" "$AUTHORIZED_GAME_URL"
```

The helper's optional `--resume` reuses already captured response files. No
PUT/POST requests are sent by either helper. They do not implement an
alternative JavaScript engine or replace the game with a test fixture.

Outputs stay under `build/tests/browser-geometry/`, including
`sdball-canvas.ppm` and the isolated common-Builder x86_64 artifact at
`native/cache/SDOS/GUI/APPS/BROWSER.BIN`. These are host tests, not new QEMU
guest evidence. No production image or `dist` output is installed by these
helpers; guest integration remains with the main image build.

### Native guest follow-up

On 2026-11-15 the exact authorized live URL (including its supplied session
query) was opened in native QEMU against a verified private copy of the main
two-volume x86_64 image. QEMU used `pc,accel=tcg`, `qemu64`, 1 GiB RAM, RTL8139
user networking, AC97, and `-snapshot`. No production image was modified.
The tested guest browser SHA-256 was
`636e7e4b3bb88fd0e7b2318815471c32370ee6468ac719e2769a738ce027777a`.

Manual procedure: enter `browser <authorized URL>` in the guest terminal;
wait for loading; click Select Level at (90,306), level 1 at (336,198), and
Skip Intro at (62,85); hold Right for 1500 ms, then Space for 1000 ms. The
actual menu, intro and auditorium rendered. Screenshots visibly show the
player moving right and jumping, followed by landing. Escape did NOT visibly
close the browser in the attempted exit capture; input delivery or exit
handling remains unresolved. The private VM was then shut down through QMP.
These few changed frames do not establish sustained animation/input
responsiveness or prove a freeze. The probe now accepts an explicit
private `-ImagePath`, isolated `-OutputDirectory`, and `-PressMilliseconds`.
The outdated process-array `status` action was not used.

Evidence is under `build/tests/browser-live-guest/x86_64/`: `base-manifest.json`,
`live-final-load.png` (menu), `live-level-select-held.png`,
`live-first-level.png` (intro), `live-game-before.png`, `live-game-right.png`,
`live-game-jump.png`, and `live-browser-closed.png` (misnamed attempted-exit
capture, browser still visible). Loading took several
minutes; a 200 ms click was missed whereas a 1000 ms press worked. The GUI
shows simplified/misaligned text and controls, and the save-failure/temporary
progress message. This is basic live guest rendering/input evidence, not a
claim of responsive, complete or visually faithful game support.

The subsequent portable-arithmetic fix bounds fit inputs to 2048, uses 32-bit
fit calculations and a fast 32-bit sampling path, and reuses `playback_divide`
only for extreme cover crops. Host pixel tests and boundary comparisons pass.
The isolated i686 link has no unresolved symbols and BSS ends at `0x16eb4c`,
below `0x180000`; i686-only `-Os` preserves the slot without a kernel change.
The new x86_64 artifact SHA-256 is
`02f253023122139e32d60b2abf85ff733e3226d6ed7e0b3b21ed73147d77a090`;
it was not booted during that initial guest run. The final matching-artifact
rerun below closes that evidence gap. The main agent owns all-architecture
release rebuilding/installing.

### Final portable-build guest verification

The final x86_64 production image was privately copied and hash-verified, and
the browser was extracted read-only from its FAT partition to verify the exact
`02f253023122139e32d60b2abf85ff733e3226d6ed7e0b3b21ed73147d77a090`
artifact was embedded. With the same QEMU configuration and exact authorized
live URL/session, the final build reached the menu, level selector, intro and
auditorium. Screenshots confirm rightward movement, jumping, landing, and a
subsequent leftward movement. A one-second Escape opened the game's visible
TIME OUT/Paused menu; a one-second X click at (625,15) closed the browser and
returned to the terminal. The owned QEMU process then exited through QMP with
code 0. VM runtime was approximately 7 minutes 15 seconds.

Separate evidence is in `build/tests/browser-live-portable/x86_64/`, with
`base-manifest.json`, extracted `embedded-BROWSER.BIN`, and `verification.json`
containing capture hashes/timestamps. Key captures are `final-menu.png`,
`final-level-select-retry.png`, `final-intro.png`, `final-game-before.png`,
`final-game-right.png`, `final-game-jump.png`, `final-game-landed.png`,
`final-game-left.png`, `final-escape-attempt.png` (game paused), and
`final-x-close.png` (terminal). No production image or code was changed for
this rerun.

This verifies a short recurring input/animation sequence and cleanup, not a
whole-game endurance or performance pass. Loading still took several minutes,
the first one-second menu click needed a retry, save persistence failed with
temporary progress used, and the layout/text remains visibly simplified.

### Explicit HTTPS certificate exceptions

Certificate validation remains enabled by default. A native red warning is
shown for an expired/not-yet-valid certificate, a hostname mismatch, or an
untrusted issuer (BearSSL 54, 56, 62). TLS alerts, transport failures, malformed
certificates, bad chain signatures, weak keys and missing RTC/trust-store
configuration do not gain a Continue button.

Continue is an explicit native mouse action. It allows normal supported methods
(GET/POST/PUT), forms, fetch, scripts, images, iframes and media for the approved
exact HTTPS host and port in this tab. Resource initiator and target must both
match that origin. Other origins never inherit consent; cross-origin redirects
drop it permanently for that request chain, strip credentials, and block
body-preserving uploads and HTTP downgrades. The warning explains that an
attacker could read or change all this data. Each additional overridable
certificate error needs its own consent; this is not global trust disablement.

A failed form is copied into tab-owned memory, including its final failing URL,
method, content type and binary body. Only **Continue and resend form** retries
that captured request. Navigation, cancellation and tab close wipe/free it.
Transport/protocol failures never grant consent or silently retry POST/PUT.
Exceptions disappear on tab close/new sessions and Cancel clears the current
tab's exception. No installed CA store is changed.

Native address-bar chrome displays a normal lock for verified HTTPS, a red
crossed lock for unverified HTTPS, and a white crossed lock for plain HTTP.
Editing the address hides the prior page's indicator until the URL matches.

The optional `http_request_policy`, `http_stream_policy`, `bearssl_https_policy`
and `bearssl_stream_policy` exports append to
the current APIs without changing `HttpResponse` or old function signatures.
Older HTTP runtimes lacking the export fail closed on an exception request.
The compatibility HTTP.LIB still compiles the same strict client core; its old
export table is unchanged. Normal callers never acquire browser exceptions.

Focused verification:
`tests/https_policy_test.py` uses a real localhost TLS server and production
HTTP/BearSSL cores for valid, self-signed, hostname, expiry, bad-signature and
malformed-TLS cases. `tests/browser_tls_navigation_test.sh` tests real browser
navigation, redirects, explicit binary POST retry, subresources and tab teardown.
`tests/browser_tls_ui_test.sh` renders the native controls at 640/320 pixels.
`tests/https_selected_compile.sh` and `tests/browser_tabs_compile.sh` check the
library and i686 app slot limits without packaging a release image.
`tests/https_allarch_compile.py` checks the x86_64 browser and both ARM boards'
browser/CLIENT/BearSSL links using existing vendor archives and cached toolchains.

### Remaining compatibility limits

- Layout remains a bounded text/box/overlay implementation, not standards-grade
  flex/grid, font shaping, transforms, or complete overflow and stacking. The
  loading-CSS milestone adds cached layered gradients, rounded boxes, percentage
  progress spans, integer bitmap font scaling and bounded translate-keyframe
  animation; see `research/browser-loading-css.md` and
  `tests/browser_loading_test.sh`. These are subsets, not full CSS support.
  There are 256 CSS rules, 32 form fields,
  64 positioned overlays, 8,192 DOM nodes, and 1,024 text lines.
- Canvas remains software rasterized with simplified paths/strokes/text,
  nearest-neighbor scaling, and incomplete compositing, shadows, filters,
  dash rendering, and image-data APIs. Canvas surfaces are capped at 2048x2048.
- DOM, selectors, events, input types, focus, keyboard modifiers, and HTML
  recovery are subsets. ES modules/imports and modern framework behavior are
  not established by successful execution of this game's single script.
- Script fetch supports bounded GET/POST/PUT requests under the browser's origin
  policy, not unrestricted cross-origin access. A restricted request-header
  allowlist includes `Range`; see
  [Script fetch limits](#script-fetch-limits) for current bounds and unsupported
  options. Persistent web storage, workers, service workers, WebGL, and modern web
  platform APIs remain absent or incomplete. AudioContext decoding currently
  accepts PCM WAV, not the game's Ogg samples.
- Live URL response replay and a basic native guest session are verified.
  Remote save persistence, all episodes, long-running gameplay, acceptable performance, and
  complete page fidelity are not verified by this milestone. Do not describe
  this browser as fully compatible or as suitable for hostile pages.

Modified files for this milestone: this README, `main.c`, `browser_script.h`, `build.conf`,
`tests/browser_geometry_test.c`, `tests/browser_geometry_test.sh`, and
`tests/browser_geometry_build.py`, `tests/browser_target_fetch.py`, and
`tests/browser_game_probe.ps1`.
