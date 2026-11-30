#ifndef FXP_SDK_RT_H
#define FXP_SDK_RT_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void  *fxp_rt_memset(void *dst, int c, size_t n);
void  *fxp_rt_memcpy(void *dst, const void *src, size_t n);
void  *fxp_rt_memmove(void *dst, const void *src, size_t n);
int    fxp_rt_memcmp(const void *a, const void *b, size_t n);

size_t fxp_rt_strlen(const char *s);
size_t fxp_rt_strnlen(const char *s, size_t maxlen);
void   fxp_rt_strlcpy(char *dst, const char *src, size_t cap);
char  *fxp_rt_strcpy(char *dst, const char *src);
char  *fxp_rt_stpcpy(char *dst, const char *src);
char  *fxp_rt_strncpy(char *dst, const char *src, size_t n);
int    fxp_rt_strcmp(const char *a, const char *b);
int    fxp_rt_strncmp(const char *a, const char *b, size_t n);
int    fxp_rt_strcasecmp(const char *a, const char *b);
int    fxp_rt_strncasecmp(const char *a, const char *b, size_t n);
char  *fxp_rt_strchr(const char *s, int c);
char  *fxp_rt_strstr(const char *haystack, const char *needle);

int    fxp_rt_vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap);
int    fxp_rt_snprintf(char *buf, size_t cap, const char *fmt, ...);

float  fxp_rt_fabsf(float x);
float  fxp_rt_sqrtf(float x);
float  fxp_rt_floorf(float x);
float  fxp_rt_ceilf(float x);
float  fxp_rt_roundf(float x);
float  fxp_rt_sinf(float x);
float  fxp_rt_cosf(float x);
float  fxp_rt_log10f(float x);
float  fxp_rt_atan2f(float y, float x);

#ifdef __cplusplus
}
#endif

#endif /* FXP_SDK_RT_H */
