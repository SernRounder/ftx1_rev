#ifndef FXP_LIBC_SHIM_STDLIB_H
#define FXP_LIBC_SHIM_STDLIB_H
#include "compat_libc.h"
#ifndef abs
static inline int abs(int x) { return x < 0 ? -x : x; }
#endif
static inline int atoi(const char *s)
{
    int neg = 0, v = 0;
    if (!s) return 0;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') { s++; }
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return neg ? -v : v;
}
#endif
