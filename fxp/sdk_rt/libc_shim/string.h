#ifndef FXP_LIBC_SHIM_STRING_H
#define FXP_LIBC_SHIM_STRING_H
#include "compat_libc.h"
static inline char *strcat(char *dst, const char *src)
{
    char *p = dst;
    while (*p) p++;
    while (*src) *p++ = *src++;
    *p = '\0';
    return dst;
}
#endif
