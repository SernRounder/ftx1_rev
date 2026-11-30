#include "fxp_sdk_rt.h"

void *fxp_rt_memset(void *dst, int c, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    uint8_t v = (uint8_t)c;
    while (n && (((uintptr_t)d) & 3u)) {
        *d++ = v;
        --n;
    }
    uint32_t w = (uint32_t)v | ((uint32_t)v << 8) | ((uint32_t)v << 16) | ((uint32_t)v << 24);
    uint32_t *dw = (uint32_t *)d;
    while (n >= 4u) {
        *dw++ = w;
        n -= 4u;
    }
    d = (uint8_t *)dw;
    while (n--)
        *d++ = v;
    return dst;
}

void *fxp_rt_memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if ((((uintptr_t)d | (uintptr_t)s) & 3u) == 0u) {
        uint32_t *dw = (uint32_t *)d;
        const uint32_t *sw = (const uint32_t *)s;
        while (n >= 4u) {
            *dw++ = *sw++;
            n -= 4u;
        }
        d = (uint8_t *)dw;
        s = (const uint8_t *)sw;
    }
    while (n--)
        *d++ = *s++;
    return dst;
}

void *fxp_rt_memmove(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d == s || n == 0u)
        return dst;
    if (d < s || d >= s + n)
        return fxp_rt_memcpy(dst, src, n);
    d += n;
    s += n;
    while (n--)
        *--d = *--s;
    return dst;
}

int fxp_rt_memcmp(const void *a, const void *b, size_t n)
{
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    while (n--) {
        if (*pa != *pb)
            return (int)*pa - (int)*pb;
        ++pa;
        ++pb;
    }
    return 0;
}

size_t fxp_rt_strlen(const char *s)
{
    size_t n = 0u;
    while (s && s[n])
        ++n;
    return n;
}

size_t fxp_rt_strnlen(const char *s, size_t maxlen)
{
    size_t n = 0u;
    while (s && n < maxlen && s[n])
        ++n;
    return n;
}

void fxp_rt_strlcpy(char *dst, const char *src, size_t cap)
{
    if (!dst || cap == 0u)
        return;
    size_t i = 0u;
    if (src) {
        while (i + 1u < cap && src[i]) {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

char *fxp_rt_strcpy(char *dst, const char *src)
{
    char *p = dst;
    while (src && *src)
        *p++ = *src++;
    *p = '\0';
    return dst;
}

char *fxp_rt_stpcpy(char *dst, const char *src)
{
    while (src && *src)
        *dst++ = *src++;
    *dst = '\0';
    return dst;
}

char *fxp_rt_strncpy(char *dst, const char *src, size_t n)
{
    size_t i = 0u;
    while (i < n && src && src[i]) {
        dst[i] = src[i];
        ++i;
    }
    while (i < n)
        dst[i++] = '\0';
    return dst;
}

int fxp_rt_strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

int fxp_rt_strncmp(const char *a, const char *b, size_t n)
{
    while (n && *a && *a == *b) {
        ++a;
        ++b;
        --n;
    }
    return n ? ((int)(uint8_t)*a - (int)(uint8_t)*b) : 0;
}

static char to_upper_ch(char c)
{
    return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

int fxp_rt_strcasecmp(const char *a, const char *b)
{
    while (*a && to_upper_ch(*a) == to_upper_ch(*b)) {
        ++a;
        ++b;
    }
    return (int)(uint8_t)to_upper_ch(*a) - (int)(uint8_t)to_upper_ch(*b);
}

int fxp_rt_strncasecmp(const char *a, const char *b, size_t n)
{
    while (n && *a && to_upper_ch(*a) == to_upper_ch(*b)) {
        ++a;
        ++b;
        --n;
    }
    return n ? ((int)(uint8_t)to_upper_ch(*a) - (int)(uint8_t)to_upper_ch(*b)) : 0;
}

char *fxp_rt_strchr(const char *s, int c)
{
    if (!s)
        return NULL;
    char ch = (char)c;
    for (; *s; ++s) {
        if (*s == ch)
            return (char *)(uintptr_t)s;
    }
    return (ch == '\0') ? (char *)(uintptr_t)s : NULL;
}

char *fxp_rt_strstr(const char *haystack, const char *needle)
{
    if (!haystack || !needle)
        return NULL;
    if (!needle[0])
        return (char *)(uintptr_t)haystack;
    for (; *haystack; ++haystack) {
        size_t i = 0u;
        while (needle[i] && haystack[i] == needle[i])
            ++i;
        if (!needle[i])
            return (char *)(uintptr_t)haystack;
    }
    return NULL;
}

/* Compact freestanding vsnprintf/snprintf supporting %s %c %d %i %u %x %X %ld %lu %zu %p */
static void out_ch(char *buf, size_t cap, size_t *pos, char ch)
{
    if (*pos + 1u < cap)
        buf[*pos] = ch;
    (*pos)++;
}

static void fmt_uint(char *buf, size_t cap, size_t *pos, unsigned long long v,
                     unsigned base, int upper, int neg, int width, char pad, int left)
{
    char tmp[24];
    unsigned n = 0u;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    do {
        tmp[n++] = digits[v % base];
        v /= base;
    } while (v && n < sizeof(tmp));

    int total = (int)n + (neg ? 1 : 0);
    int pad_cnt = (width > total) ? (width - total) : 0;
    if (!left && pad != '0') {
        for (int i = 0; i < pad_cnt; ++i)
            out_ch(buf, cap, pos, ' ');
    }
    if (neg)
        out_ch(buf, cap, pos, '-');
    if (!left && pad == '0') {
        for (int i = 0; i < pad_cnt; ++i)
            out_ch(buf, cap, pos, '0');
    }
    while (n > 0u)
        out_ch(buf, cap, pos, tmp[--n]);
    if (left) {
        for (int i = 0; i < pad_cnt; ++i)
            out_ch(buf, cap, pos, ' ');
    }
}

int fxp_rt_vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap)
{
    size_t pos = 0u;
    if (!fmt) {
        if (buf && cap)
            buf[0] = '\0';
        return 0;
    }
    for (; *fmt; ++fmt) {
        if (*fmt != '%') {
            out_ch(buf, cap, &pos, *fmt);
            continue;
        }
        ++fmt;
        if (*fmt == '%') {
            out_ch(buf, cap, &pos, '%');
            continue;
        }
        int left = 0, plus = 0;
        char pad = ' ';
        while (*fmt == '-' || *fmt == '0' || *fmt == '+') {
            if (*fmt == '-') left = 1;
            else if (*fmt == '0') pad = '0';
            else if (*fmt == '+') plus = 1;
            ++fmt;
        }
        int width = 0;
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (*fmt - '0');
            ++fmt;
        }
        int prec = -1;
        if (*fmt == '.') {
            ++fmt;
            prec = 0;
            while (*fmt >= '0' && *fmt <= '9') {
                prec = prec * 10 + (*fmt - '0');
                ++fmt;
            }
        }
        int lmod = 0;
        if (*fmt == 'l') {
            lmod = 1;
            ++fmt;
            if (*fmt == 'l') {
                lmod = 2;
                ++fmt;
            }
        } else if (*fmt == 'z') {
            lmod = 1;
            ++fmt;
        }
        char spec = *fmt;
        if (!spec)
            break;
        if (spec == 's') {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            size_t slen = fxp_rt_strlen(s);
            if (prec >= 0 && (size_t)prec < slen)
                slen = (size_t)prec;
            int pad_cnt = (width > (int)slen) ? (width - (int)slen) : 0;
            if (!left) {
                for (int i = 0; i < pad_cnt; ++i)
                    out_ch(buf, cap, &pos, ' ');
            }
            for (size_t i = 0u; i < slen; ++i)
                out_ch(buf, cap, &pos, s[i]);
            if (left) {
                for (int i = 0; i < pad_cnt; ++i)
                    out_ch(buf, cap, &pos, ' ');
            }
        } else if (spec == 'c') {
            char ch = (char)va_arg(ap, int);
            out_ch(buf, cap, &pos, ch);
        } else if (spec == 'd' || spec == 'i') {
            long long sv = (lmod == 2) ? va_arg(ap, long long)
                         : (lmod == 1) ? (long long)va_arg(ap, long)
                                       : (long long)va_arg(ap, int);
            int neg = (sv < 0);
            unsigned long long uv = neg ? (unsigned long long)(-(sv + 1)) + 1ull : (unsigned long long)sv;
            if (plus && !neg)
                out_ch(buf, cap, &pos, '+');
            fmt_uint(buf, cap, &pos, uv, 10u, 0, neg, width, pad, left);
        } else if (spec == 'u' || spec == 'x' || spec == 'X') {
            unsigned long long uv = (lmod == 2) ? va_arg(ap, unsigned long long)
                                  : (lmod == 1) ? (unsigned long long)va_arg(ap, unsigned long)
                                                : (unsigned long long)va_arg(ap, unsigned int);
            unsigned base = (spec == 'u') ? 10u : 16u;
            fmt_uint(buf, cap, &pos, uv, base, spec == 'X', 0, width, pad, left);
        } else if (spec == 'p') {
            uintptr_t pv = (uintptr_t)va_arg(ap, void *);
            out_ch(buf, cap, &pos, '0');
            out_ch(buf, cap, &pos, 'x');
            fmt_uint(buf, cap, &pos, (unsigned long long)pv, 16u, 0, 0, 8, '0', 0);
        } else {
            out_ch(buf, cap, &pos, spec);
        }
    }
    if (buf && cap > 0u)
        buf[(pos < cap) ? pos : (cap - 1u)] = '\0';
    return (int)pos;
}

int fxp_rt_snprintf(char *buf, size_t cap, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = fxp_rt_vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    return r;
}

float fxp_rt_fabsf(float x) { return x < 0.0f ? -x : x; }

float fxp_rt_sqrtf(float x)
{
    if (x <= 0.0f)
        return 0.0f;
#if defined(__ARM_FP)
    float r;
    __asm__("vsqrt.f32 %0, %1" : "=t"(r) : "t"(x));
    return r;
#else
    float r = x > 1.0f ? x * 0.5f : 1.0f;
    for (int i = 0; i < 6; ++i)
        r = 0.5f * (r + x / r);
    return r;
#endif
}

float fxp_rt_floorf(float x)
{
    int i = (int)x;
    return (x < (float)i) ? (float)(i - 1) : (float)i;
}

float fxp_rt_ceilf(float x)
{
    int i = (int)x;
    return (x > (float)i) ? (float)(i + 1) : (float)i;
}

float fxp_rt_roundf(float x)
{
    return (x >= 0.0f) ? fxp_rt_floorf(x + 0.5f) : fxp_rt_ceilf(x - 0.5f);
}

float fxp_rt_sinf(float x)
{
    const float two_pi = 6.28318530718f;
    const float pi = 3.14159265359f;
    const float half_pi = 1.57079632679f;
    while (x > pi) x -= two_pi;
    while (x < -pi) x += two_pi;
    if (x > half_pi) x = pi - x;
    else if (x < -half_pi) x = -pi - x;
    float x2 = x * x;
    return x * (1.0f + x2 * (-1.0f / 6.0f + x2 * (1.0f / 120.0f - x2 / 5040.0f)));
}

float fxp_rt_cosf(float x)
{
    return fxp_rt_sinf(x + 1.57079632679f);
}

float fxp_rt_log10f(float x)
{
    if (x <= 0.0f)
        return -38.0f;
    union { float f; uint32_t u; } v = { x };
    int exp2 = (int)((v.u >> 23) & 0xFFu) - 127;
    v.u = (v.u & 0x007FFFFFu) | 0x3F800000u; /* mantissa in [1, 2) */
    float m = v.f;
    float t = (m - 1.0f) / (m + 1.0f);
    float t2 = t * t;
    float ln_m = 2.0f * t * (1.0f + t2 * (1.0f / 3.0f + t2 * (1.0f / 5.0f + t2 / 7.0f)));
    float log2_x = (float)exp2 + ln_m * 1.44269504089f;
    return log2_x * 0.30102999566f;
}

float fxp_rt_atan2f(float y, float x)
{
    const float pi = 3.14159265359f;
    const float half_pi = 1.57079632679f;
    if (x == 0.0f)
        return (y > 0.0f) ? half_pi : (y < 0.0f ? -half_pi : 0.0f);
    float ax = fxp_rt_fabsf(x);
    float ay = fxp_rt_fabsf(y);
    float r, ang;
    if (ax >= ay) {
        r = ay / ax;
        float r2 = r * r;
        ang = r * (0.9998660f + r2 * (-0.3302995f + r2 * (0.1801410f + r2 * (-0.0851330f + r2 * 0.0208351f))));
    } else {
        r = ax / ay;
        float r2 = r * r;
        ang = half_pi - r * (0.9998660f + r2 * (-0.3302995f + r2 * (0.1801410f + r2 * (-0.0851330f + r2 * 0.0208351f))));
    }
    if (x < 0.0f)
        ang = pi - ang;
    return (y < 0.0f) ? -ang : ang;
}
