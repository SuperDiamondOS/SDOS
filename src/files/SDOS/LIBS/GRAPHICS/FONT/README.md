# SDOS Unicode Font API

The small client header shares UTF-8 decoding and a versioned loader interface
between GUI apps, the browser DOM renderer, and QuickJS Canvas. Glyph data and
rasterization live exclusively in `/SDOS/LIBS/GRAPHICS/FONT.LIB`, a relocatable
heap-loaded ELF library. Applications do not embed the table. Existing GUI.FNT
supplies ASCII and preserves current UI dimensions, including when FONT.LIB is
absent, has an incompatible ABI, or cannot allocate its cache.

- `sdos_utf8_next` decodes within an explicit end pointer. It rejects overlong
  encodings, surrogates, out-of-range and truncated sequences. An invalid byte
  produces U+FFFD and advances one byte.
- `sdos_utf8_encode` encodes a scalar without partially writing a caller string.
- Zero-initialize `SdosFontClient`, call `sdos_font_open` at session startup,
  and `sdos_font_close` at shutdown. Open failure is sticky until close; no
  glyph draw performs library open or file I/O. Close frees the context before
  releasing the library handle. Reopening a closed client is supported.
- The versioned `SdosFontApi.contains` tests exact subset membership.
- `sdos_font_mask` copies an 8x8 or 16x16 square mask into caller scratch. The
  returned pointer always points to that scratch, never into a mutable library
  cache. Each client has its own 128-entry heap cache (under 10 KiB). Distinct
  clients/processes cannot invalidate each other's returned masks. A client is
  intended for one rendering thread; immutable library data can be shared.
- Masks are prepared once per cache miss, including missing-glyph results.
  Enlarged text uses 16px source detail; small text uses conservative 8px
  coverage reduction. CSS and Canvas scale these masks without parsing fonts.

## Lifetime And Packaging

`gui_canvas_init` acquires a lease once per original canvas address; repeated
initialization for resize does not add a lease. `gui_canvas_close` releases it.
Up to 16 owners in one translation unit share a client, and the last close
unloads it. Additional owners fall back to ASCII without allocation. Clipped
copies borrow the pointer and cannot release the original's lease. Consumers
close on normal GUI exit and post-initialization error paths. Canvas opens
once on its first successful surface creation and closes at web_canvas_close.

The existing library loader's 4 MiB heap-image limit, not the legacy 256 KiB
application slot, applies to FONT.LIB. Its own new image/file limit is 512 KiB.
No existing application, kernel, or paging limits are raised. The library's
`SDOS_EXTRA_INPUTS="../vendor/unifont/font_data.h"` explicitly hashes the table
(paths are relative to src). Updating glyph data therefore rebuilds FONT.LIB
without putting vendor data into the global source-header digest. Only
FONT.LIB declares the Unifont vendor notices; clients contain no font assets.

With FONT.LIB unavailable, non-ASCII cells display the live GUI.FNT question
mark or a built-in missing-glyph box. This degraded fallback is not Unicode
coverage. A session close/reopen retries availability; failed loads are not
retried every frame.

## Coverage

6,640 source records from GNU Unifont 16.0.04: ASCII, U+00A0..U+052F
(Latin extensions, Greek, Cyrillic), U+1E00..U+1EFF, U+2000..U+27FF
(punctuation, currency, arrows, maths, symbols, dingbats), U+2B00..U+2BFF,
U+FFFD, and U+1F000..U+1FAFF (supplementary symbols/pictographs, including
U+1F396 military medal and U+1F3C5 sports medal). Upstream unassigned-codepoint
placeholders may occur within these ranges. Missing records use U+FFFD, not
ASCII transliteration. See `vendor/unifont/subset.hex` for the exact set.

## Browser Integration And Limits

BrowserLine keeps one Unicode scalar per existing layout cell in codepoints;
text retains ASCII control/layout metadata, with DEL identifying scalar cells.
Both normal and overlay text use the shared CSS line renderer. UTF-8 and
numeric entities retain supplementary scalars. Attribute decoding writes
bounded UTF-8 without splitting encoded scalars. Named entities are a documented
common subset in browser_unicode.h; unknown names remain literal.

All glyphs are monochrome and fixed-cell. This is bitmap scaling, not a TTF/
OpenType outline loader. No color emoji, shaping, bidi reordering, ligatures,
grapheme clustering, skin-tone/flag/ZWJ composition, or combining-mark placement
is promised. Joiners and variation selectors have zero cell advance; visible
bases in a sequence render independently. CJK and complex-script coverage is
not bundled. At 8px, detailed emoji are necessarily coarse; 16px+ is clearer.

Canvas drawing/alignment and WEB.JS measureText count the same decoded scalar
cells, excluding joiners and variation selectors from their advances.
Text input editing/caret movement remains byte-based; this milestone covers
DOM display, GUI labels, and Canvas rendering, not Unicode text editing.

## Verification

Run `sh tests/font_unicode_test.sh` under WSL/Linux. It compiles only focused
host tests with ASan/UBSan: all scalar UTF-8 round-trips, malformed encodings,
bounded entities, DOM storage/wrapping, real star/heart/medal masks, cache hits,
GUI/CSS clipping, scaled text, and Canvas alignment. No full OS build required.
Lifecycle fixtures cover failed open/export/ABI/allocation, sticky fallback,
independent caches, mask copying, GUI leases, close and reopen.

`python3 tests/font_library_build_test.py` builds only real i686 FONT.LIB,
PYTHON.BIN and CLOCK.BIN in an isolated test directory. It checks the unchanged
app file/BSS limits, absence of the table symbol in applications, explicit
library table dependencies, notice collection, and executes the real ELF
library through the existing i686 loader, including relocation and cleanup.
