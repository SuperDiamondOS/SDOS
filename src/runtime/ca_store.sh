# Shared, architecture-independent trust-store generation.
write_u32_le() {
    le_value=$1
    le_bytes=$(printf '\\%03o\\%03o\\%03o\\%03o' \
        "$((le_value & 255))" "$(((le_value >> 8) & 255))" \
        "$(((le_value >> 16) & 255))" "$(((le_value >> 24) & 255))")
    printf '%b' "$le_bytes"
}

generate_ca_store() {
    ca_source="$SCRIPT_DIR/cacert.pem"
    ca_cache="$VENDOR_BUILD_DIR/ca"
    ca_stamp="$ca_cache/.source.sha256"
    ca_digest=$(sha256sum "$ca_source" | cut -d' ' -f1)
    if [ -d "$ca_cache" ] && [ -f "$ca_cache/BUNDLE.BIN" ] && \
       [ -f "$ca_stamp" ] && [ "$(cat "$ca_stamp")" = "$ca_digest" ]; then
        echo 'Mozilla CA store: cached.'
        return
    fi
    ca_tmp="$VENDOR_BUILD_DIR/ca.tmp"
    rm -rf "$ca_tmp" "$ca_cache"
    mkdir -p "$ca_tmp/pem" "$ca_cache"
    awk -v outdir="$ca_tmp/pem" '
        /-----BEGIN CERTIFICATE-----/ {
            cert_index++
            file = sprintf("%s/CA%03d.PEM", outdir, cert_index - 1)
        }
        file != "" { print > file }
        /-----END CERTIFICATE-----/ { close(file); file = "" }
    ' "$ca_source"
    ca_count=0
    : > "$ca_tmp/certs.bin"
    for ca_pem in "$ca_tmp"/pem/CA*.PEM; do
        [ -f "$ca_pem" ] || continue
        ca_der="$ca_cache/$(printf 'CA%03d.DER' "$ca_count")"
        openssl x509 -in "$ca_pem" -outform DER -out "$ca_der"
        ca_size=$(wc -c < "$ca_der")
        write_u32_le "$ca_size" >> "$ca_tmp/certs.bin"
        cat "$ca_der" >> "$ca_tmp/certs.bin"
        ca_count=$((ca_count + 1))
    done
    {
        printf 'SDCA'
        write_u32_le "$ca_count"
        cat "$ca_tmp/certs.bin"
    } > "$ca_cache/BUNDLE.BIN"
    printf '%s\n' "$ca_digest" > "$ca_stamp"
    rm -rf "$ca_tmp"
    echo "Mozilla CA store: $ca_count trusted roots encoded."
}
