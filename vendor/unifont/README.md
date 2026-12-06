# SDOS Symbols

SDOS Symbols is a compact derivative of GNU Unifont 16.0.04, distributed
under SIL OFL 1.1. It is not the complete Unifont family. Original glyph
designs are credited to the Unifont contributors; see licenses/NOTICE.txt,
licenses/OFL-1.1.txt and licenses/COPYING.txt.

The generated, sorted table includes the upstream entries in these ranges:
U+0020..U+007E, U+00A0..U+052F, U+1E00..U+1EFF, U+2000..U+27FF,
U+2B00..U+2BFF, U+FFFD, U+1F000..U+1FAFF. Some upstream entries represent
unassigned characters; the table is a coverage subset, not an assertion
that every scalar in those blocks is a supported Unicode character.

Run `python3 vendor/unifont/generate.py` to regenerate the header from the
checked-in subset.hex. `--import-upstream BASE.hex.gz UPPER.hex.gz` selects
the ranges from official compressed HEX downloads. The importer rejects
malformed records, duplicate scalars, and unsupported dimensions.

Primary sources used for this choice:
- https://unifoundry.com/unifont/index.html (format, licensing, shaping limits)
- https://unifoundry.com/pub/unifont/unifont-16.0.04/font-builds/
- https://unifoundry.com/OFL-1.1.txt

Only build-time trusted bitmap data is consumed. There is no runtime font
file parser, dynamic download, TTF bytecode, or stb_truetype dependency.
The generated table is compiled only into the heap-loaded FONT.LIB package,
not GUI applications or QuickJS. The package declares the table as an explicit
build input and owns the font license notices.
