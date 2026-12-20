#!/bin/sh
# Import unmodified official sources and the compiler-discovered header closure.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
work=${1:?usage: import.sh /tmp/extraction-directory}
archive="$work/libwebp-1.6.0.tar.gz"
upstream="$work/libwebp-1.6.0"
printf '%s  %s\n' e4ab7009bf0629fd11982d4c2aa83964cf244cffba7347ecd39019a9e38c4564 "$archive" | sha256sum -c -
cd "$upstream"
deps=$(mktemp)
trap 'rm -f "$deps"' EXIT
while IFS= read -r source; do
    cc -MM -DNDEBUG -DHAVE_CONFIG_H -I"$root/vendor/libwebp/build/config" -I. "$source"
done < "$root/vendor/libwebp/build/sources.txt" | tr ' \\' '\n' | grep -E '^src/.*\.[ch]$' | sed 's@/\./@/@g' | sort -u > "$deps"
while IFS= read -r source; do
    mkdir -p "$root/vendor/libwebp/$(dirname "$source")"
    cp "$source" "$root/vendor/libwebp/$source"
done < "$deps"
mkdir -p "$root/vendor/libwebp/licenses"
cp COPYING PATENTS AUTHORS "$root/vendor/libwebp/licenses/"
sha256sum $(cat "$deps") > "$root/vendor/libwebp/build/upstream.sha256"
printf 'Imported %s upstream source/header files.\n' "$(wc -l < "$deps")"
