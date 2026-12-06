#include "py_float.h"

#define FRACTION 0x000fffffffffffffULL
#define HIDDEN (1ULL << 52)
typedef struct Parts { int sign, exponent; PyFloat mantissa; } Parts;

int pf_nan(PyFloat x) { return (x & ~PF_SIGN) > PF_INF; }
int pf_zero(PyFloat x) { return (x & ~PF_SIGN) == 0; }
static int infinity(PyFloat x) { return (x & ~PF_SIGN) == PF_INF; }
static PyFloat jam(PyFloat x, unsigned n) {
    if (!n) return x;
    if (n >= 64) return x != 0;
    return (x >> n) | ((x << (64 - n)) != 0);
}
static Parts unpack(PyFloat x) {
    Parts p = {(int)(x >> 63), (int)((x >> 52) & 2047) - 1023, x & FRACTION};
    if (p.exponent != -1023) p.mantissa |= HIDDEN;
    else {
        p.exponent = -1022;
        if (p.mantissa) while (p.mantissa < HIDDEN) { p.mantissa <<= 1; p.exponent--; }
    }
    return p;
}
/* Three low bits carry guard, round and sticky information. Round to nearest,
 * ties to even, including gradual underflow and carry into the next exponent. */
static PyFloat pack(int sign, int exponent, PyFloat sig) {
    PyFloat s = sign ? PF_SIGN : 0;
    if (!sig) return s;
    while (sig >= (1ULL << 56)) { sig = jam(sig, 1); exponent++; }
    while (sig < (1ULL << 55)) { sig <<= 1; exponent--; }
    if (exponent < -1022) { sig = jam(sig, (unsigned)(-1022 - exponent)); exponent = -1022; }
    PyFloat m = sig >> 3;
    if ((sig & 7) > 4 || ((sig & 7) == 4 && (m & 1))) m++;
    if (m >= (1ULL << 53)) { m >>= 1; exponent++; }
    if (exponent > 1023) return s | PF_INF;
    return s | (m >= HIDDEN ? (PyFloat)(exponent + 1023) << 52 : 0) | (m & FRACTION);
}
PyFloat pf_int(int n) {
    unsigned magnitude = n < 0 ? 0U - (unsigned)n : (unsigned)n;
    return pack(n < 0, 52, (PyFloat)magnitude << 3);
}
int pf_compare(PyFloat a, PyFloat b) {
    if (pf_nan(a) || pf_nan(b)) return 2;
    if (a == b || (pf_zero(a) && pf_zero(b))) return 0;
    if ((a ^ b) & PF_SIGN) return a & PF_SIGN ? -1 : 1;
    return a & PF_SIGN ? (a > b ? -1 : 1) : (a < b ? -1 : 1);
}
PyFloat pf_add(PyFloat a, PyFloat b) {
    if (pf_nan(a) || pf_nan(b)) return PF_NAN;
    if (infinity(a) || infinity(b)) return infinity(a) && infinity(b) && a != b ? PF_NAN : infinity(a) ? a : b;
    if (pf_zero(a) && pf_zero(b)) return a & b & PF_SIGN;
    if (pf_zero(a)) return b;
    if (pf_zero(b)) return a;
    Parts x = unpack(a), y = unpack(b);
    if (x.exponent < y.exponent || (x.exponent == y.exponent && x.mantissa < y.mantissa)) { Parts t = x; x = y; y = t; }
    PyFloat large = x.mantissa << 3;
    PyFloat small = jam(y.mantissa << 3, (unsigned)(x.exponent - y.exponent));
    PyFloat result = x.sign == y.sign ? large + small : large - small;
    return pack(result ? x.sign : 0, x.exponent, result);
}
PyFloat pf_mul(PyFloat a, PyFloat b) {
    PyFloat sign = (a ^ b) & PF_SIGN;
    if (pf_nan(a) || pf_nan(b)) return PF_NAN;
    if (infinity(a) || infinity(b)) return pf_zero(a) || pf_zero(b) ? PF_NAN : sign | PF_INF;
    if (pf_zero(a) || pf_zero(b)) return sign;
    Parts x = unpack(a), y = unpack(b);
    PyFloat a0 = (unsigned)x.mantissa, a1 = x.mantissa >> 32;
    PyFloat b0 = (unsigned)y.mantissa, b1 = y.mantissa >> 32;
    PyFloat cross1 = a0 * b1, cross2 = a1 * b0;
    PyFloat low = a0 * b0, high = a1 * b1 + (cross1 >> 32) + (cross2 >> 32);
    PyFloat old = low; low += cross1 << 32; high += low < old;
    old = low; low += cross2 << 32; high += low < old;
    PyFloat sig = (high << 15) | (low >> 49) | ((low & ((1ULL << 49) - 1)) != 0);
    return pack(sign != 0, x.exponent + y.exponent, sig);
}
PyFloat pf_div(PyFloat a, PyFloat b) {
    PyFloat sign = (a ^ b) & PF_SIGN;
    if (pf_nan(a) || pf_nan(b)) return PF_NAN;
    if ((infinity(a) && infinity(b)) || (pf_zero(a) && pf_zero(b))) return PF_NAN;
    if (infinity(a) || pf_zero(b)) return sign | PF_INF;
    if (infinity(b) || pf_zero(a)) return sign;
    Parts x = unpack(a), y = unpack(b);
    PyFloat rem = x.mantissa, quotient = 0;
    if (rem >= y.mantissa) { rem -= y.mantissa; quotient = 1; }
    for (unsigned i = 0; i < 55; i++) {
        rem <<= 1; quotient <<= 1;
        if (rem >= y.mantissa) { rem -= y.mantissa; quotient |= 1; }
    }
    return pack(sign != 0, x.exponent - y.exponent, quotient | (rem != 0));
}
static PyFloat remainder_abs(PyFloat a, PyFloat b) {
    if (pf_nan(a) || pf_nan(b) || infinity(a) || pf_zero(b)) return PF_NAN;
    if (infinity(b) || pf_zero(a)) return a;
    Parts x = unpack(a), y = unpack(b);
    if (x.exponent < y.exponent) return a;
    while (x.exponent > y.exponent) {
        if (x.mantissa >= y.mantissa) x.mantissa -= y.mantissa;
        x.mantissa <<= 1; x.exponent--;
    }
    if (x.mantissa >= y.mantissa) x.mantissa -= y.mantissa;
    return pack(x.sign, x.exponent, x.mantissa << 3);
}
PyFloat pf_floor(PyFloat a) {
    if (pf_nan(a) || infinity(a) || pf_zero(a)) return a;
    int e = (int)((a >> 52) & 2047) - 1023;
    if (e >= 52) return a;
    if (e < 0) return a & PF_SIGN ? PF_SIGN | PF_ONE : 0;
    PyFloat mask = (1ULL << (52 - e)) - 1;
    if (!(a & mask)) return a;
    PyFloat t = a & ~mask;
    return a & PF_SIGN ? pf_add(t, PF_SIGN | PF_ONE) : t;
}
void pf_divmod(PyFloat a, PyFloat b, PyFloat* quotient, PyFloat* remainder) {
    PyFloat rem = remainder_abs(a, b);
    PyFloat div = pf_div(pf_add(a, rem ^ PF_SIGN), b);
    if (!pf_zero(rem)) {
        if (!pf_nan(rem) && ((rem ^ b) & PF_SIGN)) { rem = pf_add(rem, b); div = pf_add(div, PF_SIGN | PF_ONE); }
    } else rem = b & PF_SIGN;
    if (!pf_zero(div)) {
        PyFloat floor = pf_floor(div);
        if (pf_compare(pf_add(div, floor ^ PF_SIGN), 0x3fe0000000000000ULL) == 1) floor = pf_add(floor, PF_ONE);
        div = floor;
    } else div = (a ^ b) & PF_SIGN;
    *quotient = div; *remainder = rem;
}
int pf_to_int(PyFloat a, int* out) {
    if (pf_nan(a) || infinity(a)) return 0;
    Parts p = unpack(a);
    if (!p.mantissa || p.exponent < 0) { *out = 0; return 1; }
    if (p.exponent > 31) return 0;
    unsigned magnitude = (unsigned)(p.mantissa >> (52 - p.exponent));
    if (magnitude > (p.sign ? 2147483648U : 2147483647U)) return 0;
    *out = magnitude == 2147483648U ? (-2147483647 - 1) : p.sign ? -(int)magnitude : (int)magnitude;
    return 1;
}

/* Exact integer ratios for decimal conversion. The bound accommodates 1100
 * significant decimal digits and the entire binary64 subnormal range. */
#define BIG_WORDS 192
typedef struct Big { unsigned word[BIG_WORDS]; unsigned used; } Big;
static void big_init(Big* a, PyFloat n) {
    a->word[0] = (unsigned)n; a->word[1] = (unsigned)(n >> 32);
    a->used = a->word[1] ? 2 : a->word[0] ? 1 : 0;
}
static void big_trim(Big* a) { while (a->used && !a->word[a->used - 1]) a->used--; }
static void big_copy(Big* a, const Big* b) {
    a->used = b->used; for (unsigned i = 0; i < b->used; i++) a->word[i] = b->word[i];
}
static int big_mul10(Big* a, unsigned digit) {
    PyFloat carry = digit;
    for (unsigned i = 0; i < a->used; i++) { PyFloat n = (PyFloat)a->word[i] * 10 + carry; a->word[i] = (unsigned)n; carry = n >> 32; }
    if (carry) { if (a->used == BIG_WORDS) return 0; a->word[a->used++] = (unsigned)carry; }
    return 1;
}
static int big_shift(Big* a, unsigned bits) {
    if (!a->used || !bits) return 1;
    unsigned words = bits / 32, part = bits % 32;
    if (a->used + words + (part != 0) > BIG_WORDS) return 0;
    for (unsigned i = a->used; i > 0; i--) a->word[i - 1 + words] = a->word[i - 1];
    for (unsigned i = 0; i < words; i++) a->word[i] = 0;
    a->used += words;
    if (part) {
        unsigned carry = 0;
        for (unsigned i = words; i < a->used; i++) {
            unsigned w = a->word[i]; a->word[i] = (w << part) | carry; carry = w >> (32 - part);
        }
        if (carry) a->word[a->used++] = carry;
    }
    return 1;
}
static void big_right(Big* a) {
    unsigned carry = 0;
    for (unsigned i = a->used; i > 0; i--) { unsigned w = a->word[i - 1]; a->word[i - 1] = (w >> 1) | carry; carry = w << 31; }
    big_trim(a);
}
static int big_compare(const Big* a, const Big* b) {
    if (a->used != b->used) return a->used < b->used ? -1 : 1;
    for (unsigned i = a->used; i > 0; i--) if (a->word[i - 1] != b->word[i - 1]) return a->word[i - 1] < b->word[i - 1] ? -1 : 1;
    return 0;
}
static void big_sub(Big* a, const Big* b) {
    unsigned borrow = 0;
    for (unsigned i = 0; i < a->used; i++) {
        PyFloat sub = (i < b->used ? (PyFloat)b->word[i] : 0) + borrow;
        unsigned old = a->word[i]; a->word[i] = old - (unsigned)sub; borrow = (PyFloat)old < sub;
    }
    big_trim(a);
}
static int big_bits(const Big* a) {
    if (!a->used) return 0;
    unsigned top = a->word[a->used - 1]; int n = (int)(a->used - 1) * 32;
    while (top) { n++; top >>= 1; } return n;
}
static PyFloat ratio(Big* a, Big* b, int sign) {
    Big shift;
    int exponent = big_bits(a) - big_bits(b);
    if (exponent >= 0) { big_copy(&shift, b); big_shift(&shift, (unsigned)exponent); if (big_compare(a, &shift) < 0) exponent--; }
    else { big_copy(&shift, a); big_shift(&shift, (unsigned)-exponent); if (big_compare(&shift, b) < 0) exponent--; }
    if (exponent > 1023) return (sign ? PF_SIGN : 0) | PF_INF;
    if (exponent < -1022) exponent = -1022;
    int scale = 55 - exponent;
    if (scale >= 0) big_shift(a, (unsigned)scale); else big_shift(b, (unsigned)-scale);
    int bits = big_bits(a) - big_bits(b);
    PyFloat q = 0;
    if (bits >= 0) {
        big_copy(&shift, b); big_shift(&shift, (unsigned)bits);
        for (int i = bits; i >= 0; i--) {
            if (big_compare(a, &shift) >= 0) { big_sub(a, &shift); q |= 1ULL << i; }
            big_right(&shift);
        }
    }
    return pack(sign, exponent, q | (a->used != 0));
}
static int space(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
static int digit(char c) { return c >= '0' && c <= '9'; }
static int word(const char* s, unsigned n, const char* expected) {
    unsigned i = 0;
    while (i < n && expected[i]) {
        char c = s[i]; if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (c != expected[i]) return 0;
        i++;
    }
    return i == n && !expected[i];
}
int pf_parse(const char* s, unsigned length, PyFloat* out) {
    while (length && space(*s)) { s++; length--; }
    while (length && space(s[length - 1])) length--;
    int negative = length && *s == '-';
    if (length && (*s == '+' || *s == '-')) { s++; length--; }
    PyFloat sign = negative ? PF_SIGN : 0;
    if (word(s, length, "inf") || word(s, length, "infinity")) { *out = sign | PF_INF; return 1; }
    if (word(s, length, "nan")) { *out = sign | PF_NAN; return 1; }
    unsigned pos = 0, count = 0, fraction = 0, first = 0, last = 0, mant_end;
    int dot = 0, nonzero = 0;
    while (pos < length) {
        char c = s[pos];
        if (c == '.' && !dot) { dot = 1; pos++; continue; }
        if (!digit(c)) break;
        if (c != '0') { if (!nonzero) first = count; last = count; nonzero = 1; }
        count++; if (dot) fraction++; pos++;
    }
    mant_end = pos;
    if (!count) return 0;
    int exponent = 0;
    if (pos < length && (s[pos] == 'e' || s[pos] == 'E')) {
        pos++; int exp_negative = pos < length && s[pos] == '-';
        if (pos < length && (s[pos] == '-' || s[pos] == '+')) pos++;
        unsigned begin = pos;
        while (pos < length && digit(s[pos])) { if (exponent < 1000000) exponent = exponent * 10 + s[pos] - '0'; pos++; }
        if (pos == begin) return 0;
        if (exp_negative) exponent = -exponent;
    }
    if (pos != length) return 0;
    if (!nonzero) { *out = sign; return 1; }
    exponent -= (int)fraction;
    exponent += (int)(count - 1 - last);
    unsigned significant = last - first + 1;
    int adjusted = exponent + (int)significant - 1;
    if (adjusted > 308) { *out = sign | PF_INF; return 1; }
    if (adjusted < -324) { *out = sign; return 1; }
    if (significant > 1100) return -1;
    Big numerator, denominator;
    big_init(&numerator, 0); big_init(&denominator, 1);
    unsigned index = 0;
    for (unsigned i = 0; i < mant_end; i++) {
        if (!digit(s[i])) continue;
        if (index >= first && index <= last && !big_mul10(&numerator, (unsigned)(s[i] - '0'))) return -1;
        index++;
    }
    for (int i = 0; i < exponent; i++) if (!big_mul10(&numerator, 0)) return -1;
    for (int i = 0; i < -exponent; i++) if (!big_mul10(&denominator, 0)) return -1;
    *out = ratio(&numerator, &denominator, negative); return 1;
}

static unsigned exponent_text(char* out, int exponent) {
    unsigned n = 0;
    out[n++] = 'e'; out[n++] = exponent < 0 ? '-' : '+';
    unsigned value = exponent < 0 ? (unsigned)-exponent : (unsigned)exponent;
    char reverse[4]; unsigned k = 0;
    do { reverse[k++] = (char)('0' + value % 10); value /= 10; } while (value);
    if (k < 2) reverse[k++] = '0';
    while (k) out[n++] = reverse[--k];
    return n;
}
static unsigned render_digits(char* out, const char* digits, unsigned count, int exponent) {
    unsigned at = 0;
    if (exponent < -4 || exponent >= 16) {
        out[at++] = digits[0];
        if (count > 1) { out[at++] = '.'; for (unsigned i = 1; i < count; i++) out[at++] = digits[i]; }
        at += exponent_text(out + at, exponent);
    } else if (exponent < 0) {
        out[at++] = '0'; out[at++] = '.';
        for (int i = -1; i > exponent; i--) out[at++] = '0';
        for (unsigned i = 0; i < count; i++) out[at++] = digits[i];
    } else {
        unsigned whole = (unsigned)exponent + 1;
        for (unsigned i = 0; i < whole; i++) out[at++] = i < count ? digits[i] : '0';
        out[at++] = '.';
        if (whole >= count) out[at++] = '0';
        else for (unsigned i = whole; i < count; i++) out[at++] = digits[i];
    }
    out[at] = 0; return at;
}
unsigned pf_format(PyFloat value, char out[32]) {
    unsigned prefix = 0;
    if (pf_nan(value)) { out[0] = 'n'; out[1] = 'a'; out[2] = 'n'; out[3] = 0; return 3; }
    if (value & PF_SIGN) out[prefix++] = '-';
    if (infinity(value)) { out[prefix] = 'i'; out[prefix+1] = 'n'; out[prefix+2] = 'f'; out[prefix+3] = 0; return prefix + 3; }
    if (pf_zero(value)) { out[prefix] = '0'; out[prefix+1] = '.'; out[prefix+2] = '0'; out[prefix+3] = 0; return prefix + 3; }
    Parts p = unpack(value);
    Big numerator, denominator, ten;
    big_init(&numerator, p.mantissa); big_init(&denominator, 1);
    int shift = p.exponent - 52;
    if (shift >= 0) big_shift(&numerator, (unsigned)shift); else big_shift(&denominator, (unsigned)-shift);
    int exponent = 0;
    while (big_compare(&numerator, &denominator) < 0) { big_mul10(&numerator, 0); exponent--; }
    for (;;) {
        big_copy(&ten, &denominator); big_mul10(&ten, 0);
        if (big_compare(&numerator, &ten) < 0) break;
        big_copy(&denominator, &ten); exponent++;
    }
    char digits[18];
    for (unsigned i = 0; i < 18; i++) {
        unsigned digit_value = 0;
        while (big_compare(&numerator, &denominator) >= 0) { big_sub(&numerator, &denominator); digit_value++; }
        digits[i] = (char)('0' + digit_value); big_mul10(&numerator, 0);
    }
    /* Find the shortest rounded decimal that parses back to these exact bits. */
    for (unsigned n = 1; n <= 17; n++) {
        char candidate[18]; for (unsigned i = 0; i < n; i++) candidate[i] = digits[i];
        int sticky = numerator.used != 0;
        for (unsigned i = n + 1; i < 18; i++) if (digits[i] != '0') sticky = 1;
        int exp = exponent;
        if (digits[n] > '5' || (digits[n] == '5' && (sticky || ((candidate[n-1] - '0') & 1)))) {
            unsigned i = n;
            while (i && candidate[i-1] == '9') candidate[--i] = '0';
            if (i) candidate[i-1]++; else { candidate[0] = '1'; exp++; }
        }
        unsigned used = n;
        while (used > 1 && candidate[used-1] == '0') used--;
        unsigned size = render_digits(out + prefix, candidate, used, exp);
        PyFloat roundtrip;
        if (pf_parse(out + prefix, size, &roundtrip) == 1 && roundtrip == (value & ~PF_SIGN)) return prefix + size;
    }
    return prefix + render_digits(out + prefix, digits, 17, exponent);
}
