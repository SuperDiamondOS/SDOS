Trusted roots for HTTPS certificate verification.

Required by:
  /SDOS/LIBS/NET/HTTP.LIB

The complete Mozilla CA bundle is generated from /cacert.pem during the build.
Its FAT-safe files are installed under:
  /SDOS/CONFIG/CA/TLS/CA000.DER ...
  /SDOS/CONFIG/CA/TLS/BUNDLE.BIN

BUNDLE.BIN is the fast runtime index used by BEARSSL.LIB. The individual DER
files are included for inspection and future certificate-management tools.
The roots directly in this directory remain as a compatibility fallback.
