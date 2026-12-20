#!/usr/bin/env sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
CACHE="${FFMPEG_CACHE:-$ROOT/build/vendor/ffmpeg}"
LIST="$CACHE/inputs.list"
if [ ! -f "$LIST" ] || [ "${1:-}" = --refresh ]; then
    {
        find "$CACHE/libavcodec" "$CACHE/libavutil" -name '*.d' -exec awk \
            '{for(i=1;i<=NF;i++) if($i ~ /^\//) print $i}' {} +
        printf '%s\n' "$ROOT/vendor/ffmpeg/vendor.json" "$ROOT/vendor/ffmpeg/configure" \
            "$ROOT/vendor/ffmpeg/Makefile" "$ROOT/vendor/ffmpeg/libavcodec/Makefile" \
            "$ROOT/vendor/ffmpeg/libavutil/Makefile" "$ROOT/vendor/ffmpeg/build/build.sh" \
            "$ROOT/vendor/ffmpeg/build/inputs.sh"
    } | sort -u > "$LIST"
fi
tr '\n' '\0' < "$LIST" | xargs -0 -r sha256sum | sha256sum | cut -d' ' -f1
