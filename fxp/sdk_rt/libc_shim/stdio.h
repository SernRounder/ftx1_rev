#ifndef FXP_LIBC_SHIM_STDIO_H
#define FXP_LIBC_SHIM_STDIO_H
#include "compat_libc.h"
typedef struct { int _unused; } FILE;
#define stderr ((FILE *)0)
#define stdout ((FILE *)0)
#define fprintf(...) ((int)0)
#define printf(...)  ((int)0)
#endif
