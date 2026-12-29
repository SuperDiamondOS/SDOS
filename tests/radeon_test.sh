#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/tests/radeon
r=src/files/SDOS/DRIVERS/GPU/RADEON.LIB
g=src/files/SDOS/LIBS/GRAPHICS/OPENGL.LIB
for flags in '-m32 -Os' '-O1 -g -fsanitize=address,undefined'; do
    gcc $flags -std=c99 -Wall -Wextra -Werror -Wno-misleading-indentation -I"$r" -I"$g" \
        tests/radeon_dma_test.c "$r/si_dma.c" "$g/render.c" -o build/tests/radeon/host-test
    build/tests/radeon/host-test
done
for flags in '-m32 -msse2 -Os' '-O1 -g -fsanitize=address,undefined'; do
    gcc $flags -std=c99 -Wall -Wextra -Werror -Wno-misleading-indentation -I"$r" -I"$g" \
        tests/radeon_compute_test.c "$r/si_compute.c" "$g/render.c" -x c "$r/shaders/triangles.cl" \
        -o build/tests/radeon/compute-test
    build/tests/radeon/compute-test
done
for flags in '-m32 -Os' '-O1 -g -fsanitize=address,undefined'; do
    gcc $flags -std=c99 -Wall -Wextra -Werror -Wno-misleading-indentation -I"$r" tests/radeon_gart_test.c "$r/si_gart.c" -o build/tests/radeon/gart-test
    build/tests/radeon/gart-test
done
