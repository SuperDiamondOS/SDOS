#ifndef SDOS_TLS_CLIENT_PROFILE_H
#define SDOS_TLS_CLIENT_PROFILE_H
/* Chromium-shaped TLS 1.2 ClientHello for BearSSL clients.

   BearSSL builds its ClientHello in T0 bytecode and has no hook for extra
   extensions. Instead, the first outgoing record (BearSSL's own ClientHello)
   is rewritten before it reaches TCP, and the engine's handshake transcript
   and client_random are replaced with the rewritten bytes, so Finished and
   key derivation stay consistent with what the server saw. No vendor source
   is modified.

   Safety rules (BearSSL rejects any ServerHello extension it did not send
   itself, and supports TLS 1.2 only):
   - every extension BearSSL sent is kept (same contents, except that
     signature_algorithms/supported_groups are reordered and filtered to the
     Chromium entries BearSSL also offered), so legitimate replies still match;
   - added extensions are only ones a server never answers in a TLS 1.2
     ServerHello: GREASE, key_share, psk_key_exchange_modes,
     supported_versions (listing only TLS 1.2), compress_certificate,
     application_settings and an ECH GREASE extension (all TLS 1.3-only);
   - extended_master_secret, session_ticket, status_request and
     signed_certificate_timestamp are NOT sent: servers answer them in TLS 1.2
     and BearSSL cannot process the answers;
   - TLS 1.3 cipher suites are listed (as Chromium does) but cannot be selected
     because supported_versions does not offer TLS 1.3; every TLS 1.2 suite on
     the wire is one BearSSL itself offered.
   Any parse surprise returns 0 and the original record is sent unchanged. */

#include "bearssl.h"

#define TLS_PROFILE_NONE 0
#define TLS_PROFILE_CHROMIUM 1
#define TLS_PROFILE_HELLO_MAX 1536U

struct TlsHelloView {
    const unsigned char* sni; size_t sni_len; int has_sni;
    const unsigned char* reneg; size_t reneg_len; int has_reneg;
    const unsigned char* alpn; size_t alpn_len; int has_alpn;
    const unsigned char* groups; size_t groups_len;
    const unsigned char* sigs; size_t sigs_len;
    const unsigned char* suites; size_t suites_len;
    const unsigned char* sid; size_t sid_len;
};

static unsigned tls_rd16(const unsigned char* p) { return ((unsigned)p[0] << 8) | p[1]; }

static int tls_list16_has(const unsigned char* list, size_t len, unsigned value) {
    size_t i;
    for (i = 0; i + 1U < len; i += 2U) if (tls_rd16(list + i) == value) return 1;
    return 0;
}

struct TlsOut { unsigned char* p; size_t len, cap; int bad; };
static void tls_put8(struct TlsOut* o, unsigned v) { if (o->len >= o->cap) { o->bad = 1; return; } o->p[o->len++] = (unsigned char)v; }
static void tls_put16(struct TlsOut* o, unsigned v) { tls_put8(o, v >> 8); tls_put8(o, v & 0xFFU); }
static void tls_putn(struct TlsOut* o, const unsigned char* d, size_t n) { size_t i; for (i = 0; i < n; i++) tls_put8(o, d[i]); }
static void tls_patch16(struct TlsOut* o, size_t at, size_t v) { if (!o->bad && at + 1U < o->len) { o->p[at] = (unsigned char)(v >> 8); o->p[at + 1] = (unsigned char)v; } }

/* Parse BearSSL's ClientHello handshake message (type 1, 24-bit length). */
static int tls_hello_parse(const unsigned char* m, size_t n, struct TlsHelloView* v) {
    size_t at, end, ext_end;
    memset(v, 0, sizeof(*v));
    if (n < 4U + 38U || m[0] != 1U) return 0;
    if ((((size_t)m[1] << 16) | ((size_t)m[2] << 8) | m[3]) != n - 4U) return 0;
    at = 4U + 2U + 32U;
    v->sid_len = m[at++]; if (v->sid_len > 32U || at + v->sid_len + 2U > n) return 0;
    v->sid = m + at; at += v->sid_len;
    v->suites_len = tls_rd16(m + at); at += 2U;
    if ((v->suites_len & 1U) || at + v->suites_len + 1U > n) return 0;
    v->suites = m + at; at += v->suites_len;
    at += 1U + m[at]; /* compression methods */
    if (at == n) return 1;
    if (at + 2U > n) return 0;
    ext_end = at + 2U + tls_rd16(m + at); at += 2U;
    if (ext_end != n) return 0;
    while (at < ext_end) {
        unsigned type; size_t len;
        if (at + 4U > ext_end) return 0;
        type = tls_rd16(m + at); len = tls_rd16(m + at + 2U); at += 4U;
        if (at + len > ext_end) return 0;
        end = at + len;
        switch (type) {
        case 0x0000: v->sni = m + at; v->sni_len = len; v->has_sni = 1; break;
        case 0xFF01: v->reneg = m + at; v->reneg_len = len; v->has_reneg = 1; break;
        case 0x0010: v->alpn = m + at; v->alpn_len = len; v->has_alpn = 1; break;
        case 0x000A: if (len < 2U) return 0; v->groups = m + at + 2U; v->groups_len = len - 2U; break;
        case 0x000D: if (len < 2U) return 0; v->sigs = m + at + 2U; v->sigs_len = len - 2U; break;
        case 0x000B: break;
        default: return 0; /* e.g. max_fragment_length or padding: unknown shape, keep original */
        }
        at = end;
    }
    return 1;
}

static unsigned tls_grease(unsigned char r) { r &= 0xF0U; return ((unsigned)(r | 0x0AU) << 8) | (r | 0x0AU); }

/* Writes the new handshake message into out. rnd must supply at least 192
   random bytes. Returns message length or 0. Exposed for host-side tests. */
static size_t tls_chromium_hello(const struct TlsHelloView* v, const unsigned char random32[32],
                                 const unsigned char* rnd, unsigned char* out, size_t cap) {
    static const unsigned suites12[] = {0xC02B,0xC02F,0xC02C,0xC030,0xCCA9,0xCCA8,0xC013,0xC014,0x009C,0x009D,0x002F,0x0035};
    static const unsigned sigs[] = {0x0403,0x0401,0x0503,0x0501,0x0601}; /* Chromium order without PSS/SHA-1 */
    static const unsigned groups[] = {0x001D,0x0017,0x0018};
    enum { E_SNI, E_RENEG, E_GROUPS, E_POINTS, E_ALPN, E_SIGS, E_KEYSHARE, E_PSK, E_VERSIONS, E_COMPRESS, E_ALPS, E_ECH, E_COUNT };
    unsigned order[E_COUNT];
    unsigned g_suite = tls_grease(rnd[0]), g_ext1 = tls_grease(rnd[1]), g_ext2 = tls_grease(rnd[2]);
    unsigned g_group = tls_grease(rnd[3]), g_version = tls_grease(rnd[4]);
    const unsigned char* sid_random = rnd + 8;      /* 32 */
    const unsigned char* x25519 = rnd + 40;         /* 32 */
    const unsigned char* ech = rnd + 72;            /* 33: config id + enc */
    unsigned ech_payload = 144U + 32U * (rnd[5] & 3U);
    struct TlsOut o = {out, 0, cap, 0};
    size_t i, mark, ext_mark, msg_len;
    unsigned count = 0;
    if (g_ext2 == g_ext1) g_ext2 ^= 0x1010U;
    if (v->sid_len && v->sid_len != 32U) return 0;
    tls_put8(&o, 1); tls_put8(&o, 0); tls_put16(&o, 0);           /* type + length (patched) */
    tls_put16(&o, 0x0303);
    tls_putn(&o, random32, 32);
    tls_put8(&o, 32);
    if (v->sid_len) { for (i = 0; i < 32U; i++) tls_put8(&o, i < v->sid_len ? v->sid[i] : 0); }
    else tls_putn(&o, sid_random, 32);
    mark = o.len; tls_put16(&o, 0);
    tls_put16(&o, g_suite); tls_put16(&o, 0x1301); tls_put16(&o, 0x1302); tls_put16(&o, 0x1303);
    for (i = 0; i < sizeof(suites12) / sizeof(suites12[0]); i++)
        if (tls_list16_has(v->suites, v->suites_len, suites12[i])) { tls_put16(&o, suites12[i]); count++; }
    if (!count) return 0;
    tls_patch16(&o, mark, o.len - mark - 2U);
    tls_put8(&o, 1); tls_put8(&o, 0);
    ext_mark = o.len; tls_put16(&o, 0);
    tls_put16(&o, g_ext1); tls_put16(&o, 0);
    /* Chromium permutes the non-GREASE extensions per connection. */
    for (i = 0; i < E_COUNT; i++) order[i] = (unsigned)i;
    for (i = E_COUNT - 1U; i > 0U; i--) {
        unsigned j = rnd[112 + i] % (unsigned)(i + 1U), t = order[i];
        order[i] = order[j]; order[j] = t;
    }
    for (i = 0; i < E_COUNT; i++) {
        size_t m2, k;
        switch (order[i]) {
        case E_SNI: if (v->has_sni) { tls_put16(&o, 0x0000); tls_put16(&o, (unsigned)v->sni_len); tls_putn(&o, v->sni, v->sni_len); } break;
        case E_RENEG: if (v->has_reneg) { tls_put16(&o, 0xFF01); tls_put16(&o, (unsigned)v->reneg_len); tls_putn(&o, v->reneg, v->reneg_len); } break;
        case E_ALPN: if (v->has_alpn) { tls_put16(&o, 0x0010); tls_put16(&o, (unsigned)v->alpn_len); tls_putn(&o, v->alpn, v->alpn_len); } break;
        case E_POINTS: if (v->groups_len) { tls_put16(&o, 0x000B); tls_put16(&o, 2); tls_put8(&o, 1); tls_put8(&o, 0); } break;
        case E_GROUPS:
            if (!v->groups_len) break;
            tls_put16(&o, 0x000A); m2 = o.len; tls_put16(&o, 0); tls_put16(&o, 0); tls_put16(&o, g_group);
            for (k = 0; k < sizeof(groups) / sizeof(groups[0]); k++)
                if (tls_list16_has(v->groups, v->groups_len, groups[k])) tls_put16(&o, groups[k]);
            tls_patch16(&o, m2, o.len - m2 - 2U); tls_patch16(&o, m2 + 2U, o.len - m2 - 4U);
            break;
        case E_SIGS:
            if (!v->sigs_len) break;
            tls_put16(&o, 0x000D); m2 = o.len; tls_put16(&o, 0); tls_put16(&o, 0);
            for (k = 0; k < sizeof(sigs) / sizeof(sigs[0]); k++)
                if (tls_list16_has(v->sigs, v->sigs_len, sigs[k])) tls_put16(&o, sigs[k]);
            if (o.len == m2 + 4U) return 0;
            tls_patch16(&o, m2, o.len - m2 - 2U); tls_patch16(&o, m2 + 2U, o.len - m2 - 4U);
            break;
        case E_KEYSHARE: /* never used: TLS 1.3 is not offered */
            tls_put16(&o, 0x0033); tls_put16(&o, 2U + 5U + 36U); tls_put16(&o, 5U + 36U);
            tls_put16(&o, g_group); tls_put16(&o, 1); tls_put8(&o, 0);
            tls_put16(&o, 0x001D); tls_put16(&o, 32); tls_putn(&o, x25519, 32);
            break;
        case E_PSK: tls_put16(&o, 0x002D); tls_put16(&o, 2); tls_put8(&o, 1); tls_put8(&o, 1); break;
        case E_VERSIONS: tls_put16(&o, 0x002B); tls_put16(&o, 5); tls_put8(&o, 4); tls_put16(&o, g_version); tls_put16(&o, 0x0303); break;
        case E_COMPRESS: tls_put16(&o, 0x001B); tls_put16(&o, 3); tls_put8(&o, 2); tls_put16(&o, 0x0002); break;
        case E_ALPS: tls_put16(&o, 0x44CD); tls_put16(&o, 5); tls_put16(&o, 3); tls_put8(&o, 2); tls_put8(&o, 'h'); tls_put8(&o, '2'); break;
        case E_ECH:
            tls_put16(&o, 0xFE0D); tls_put16(&o, 1U + 4U + 1U + 2U + 32U + 2U + ech_payload);
            tls_put8(&o, 0); tls_put16(&o, 0x0001); tls_put16(&o, 0x0001); tls_put8(&o, ech[0]);
            tls_put16(&o, 32); tls_putn(&o, ech + 1, 32);
            tls_put16(&o, ech_payload);
            for (k = 0; k < ech_payload; k++) tls_put8(&o, rnd[(k * 7U + 13U) % 192U] ^ (unsigned char)(k * 131U));
            break;
        }
    }
    tls_put16(&o, g_ext2); tls_put16(&o, 1); tls_put8(&o, 0);
    /* BoringSSL padding rule: pad hellos of 256..511 bytes to 512. */
    if (!o.bad && o.len > 0xFFU && o.len < 0x200U) {
        size_t pad = 0x200U - o.len;
        pad = pad >= 5U ? pad - 4U : 1U;
        tls_put16(&o, 0x0015); tls_put16(&o, (unsigned)pad);
        for (; pad; pad--) tls_put8(&o, 0);
    }
    if (o.bad) return 0;
    tls_patch16(&o, ext_mark, o.len - ext_mark - 2U);
    msg_len = o.len - 4U;
    out[1] = (unsigned char)(msg_len >> 16); out[2] = (unsigned char)(msg_len >> 8); out[3] = (unsigned char)msg_len;
    return o.len;
}

/* rec/len: the bytes BearSSL is about to write. Returns the new record
   length in out, or 0 to send the original. On success the engine now
   agrees with the rewritten hello. */
static size_t tls_profile_rewrite(br_ssl_engine_context* eng, const unsigned char* rec, size_t len,
                                  unsigned char* out, size_t cap) {
    struct TlsHelloView view;
    unsigned char rnd[192], random32[32];
    size_t msg;
    if (!eng || !rec || !out || len < 9U || cap < 5U || rec[0] != 22U || rec[1] != 3U ||
        (((size_t)rec[3] << 8) | rec[4]) + 5U != len || rec[5] != 1U) return 0;
    if (!tls_hello_parse(rec + 5, len - 5U, &view)) return 0;
    br_hmac_drbg_generate(&eng->rng, rnd, sizeof(rnd));
    memcpy(random32, rec + 5 + 4 + 2, 32);
    /* BearSSL leaves the gmt_unix_time bytes zero; Chromium sends 32 random bytes. */
    br_hmac_drbg_generate(&eng->rng, random32, 4);
    msg = tls_chromium_hello(&view, random32, rnd, out + 5, cap - 5U);
    if (!msg || msg + 5U > cap || msg > 16384U) return 0;
    out[0] = 22; out[1] = rec[1]; out[2] = rec[2];
    out[3] = (unsigned char)(msg >> 8); out[4] = (unsigned char)msg;
    memcpy(eng->client_random, random32, 32);
    br_multihash_init(&eng->mhash);
    br_multihash_update(&eng->mhash, out + 5, msg);
    return msg + 5U;
}
#endif
