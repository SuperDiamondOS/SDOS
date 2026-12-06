#ifndef SDOS_PY_FLOAT_H
#define SDOS_PY_FLOAT_H
/* IEEE binary64 bits. These routines use integer instructions only. */
typedef unsigned long long PyFloat;
#define PF_SIGN 0x8000000000000000ULL
#define PF_INF  0x7ff0000000000000ULL
#define PF_NAN  0x7ff8000000000000ULL
#define PF_ONE  0x3ff0000000000000ULL

PyFloat pf_int(int n);
/* 1: valid; 0: invalid; -1: decimal coefficient exceeds conversion limit. */
int pf_parse(const char* text, unsigned length, PyFloat* out);
unsigned pf_format(PyFloat value, char out[32]);
int pf_nan(PyFloat value);
int pf_zero(PyFloat value);
/* -1, 0, 1, or 2 (unordered NaN). */
int pf_compare(PyFloat a, PyFloat b);
PyFloat pf_add(PyFloat a, PyFloat b);
PyFloat pf_mul(PyFloat a, PyFloat b);
PyFloat pf_div(PyFloat a, PyFloat b);
PyFloat pf_floor(PyFloat a);
void pf_divmod(PyFloat a, PyFloat b, PyFloat* quotient, PyFloat* remainder);
/* Truncate toward zero; returns false for NaN, infinity, or int32 overflow. */
int pf_to_int(PyFloat a, int* out);
#endif
