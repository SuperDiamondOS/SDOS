# OpenJDK for SDOS

Adds Java 21 with its compiler (x86_64):

```sh
EXPANSIONS='openjdk' ARCH=x86_64 ./build.sh        # EXPANSIONS='cpython;openjdk' for both
ARCH=x86_64 SDOS_FS_SIZE_MB=512 ./package.sh --mbr-img
```

It is built on Linux (Debian, also in WSL), not in SDOS. The first build downloads
the OpenJDK source and the packages its build wants to `~/.cache/sdos-openjdk`
(about 3 GB, nothing is installed) and takes 10 to 20 minutes; later builds use the
result. `./build.sh` in this folder builds only this expansion, into
`dist/x86_64/expansions/openjdk/filesystem`; both ways share one cache.
`vendor/openjdk/build` here holds the recipe.

In SDOS:

```
JAVAC /SDOS/EXAMPLES/JAVA/Sort.java -d .
JAVA -cp . Sort
```

`/SDOS/PROGRAMS/OPENJDK/README.TXT` lists what is there and what is not.

Other expansions can add native libraries to the program: `vendor/<name>/build/java/build.sh`
is run by the build of OpenJDK (see `vendor/openjdk/build/sdos/build.sh`). `lwjgl` does so.
