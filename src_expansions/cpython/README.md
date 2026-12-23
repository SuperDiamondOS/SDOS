# CPython for SDOS

Adds the real Python 3.13 (x86_64) next to the built-in SDPython:

```sh
EXPANSIONS='cpython' ARCH=x86_64 ./build.sh
ARCH=x86_64 ./package.sh --mbr-img
```

The build machine needs `python3.13`. `./build.sh` in this folder builds only
this expansion, into `dist/x86_64/expansions/cpython/filesystem`; both ways share one
cache. The source is `vendor/cpython` here, unmodified; `vendor/cpython/build` holds the recipe, the SDOS modules (`sdos`, `serial`,
`native`) and a README with what works and what does not.

In SDOS: `PYTHON3 /SDOS/EXAMPLES/PYTHON/THREADS.PY`
