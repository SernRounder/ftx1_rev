#ifndef FXP_SDK_RT_COMPAT_LIBC_H
#define FXP_SDK_RT_COMPAT_LIBC_H

#include "fxp_sdk_rt.h"

#ifndef bool
typedef _Bool bool;
#define true 1
#define false 0
#endif

#define memset   fxp_rt_memset
#define memcpy   fxp_rt_memcpy
#define memmove  fxp_rt_memmove
#define memcmp   fxp_rt_memcmp
#define strlen   fxp_rt_strlen
#define strnlen  fxp_rt_strnlen
#define strcpy   fxp_rt_strcpy
#define stpcpy   fxp_rt_stpcpy
#define strncpy  fxp_rt_strncpy
#define strcmp   fxp_rt_strcmp
#define strncmp  fxp_rt_strncmp
#define strchr   fxp_rt_strchr
#define strstr   fxp_rt_strstr
#define snprintf fxp_rt_snprintf
#define vsnprintf fxp_rt_vsnprintf

#define fabsf    fxp_rt_fabsf
#define sqrtf    fxp_rt_sqrtf
#define floorf   fxp_rt_floorf
#define ceilf    fxp_rt_ceilf
#define roundf   fxp_rt_roundf
#define sinf     fxp_rt_sinf
#define cosf     fxp_rt_cosf
#define log10f   fxp_rt_log10f
#define atan2f   fxp_rt_atan2f

#ifndef __FLT_EPSILON__
#define FLT_EPSILON 1.19209290e-7f
#else
#define FLT_EPSILON __FLT_EPSILON__
#endif

#ifndef INT_MAX
#define INT_MAX 0x7FFFFFFF
#endif

#endif /* FXP_SDK_RT_COMPAT_LIBC_H */
