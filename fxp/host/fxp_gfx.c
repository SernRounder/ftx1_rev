#include "fxp_gfx.h"

#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

/* V1.1: Hardware Layer 5 Chroma-Key (GR3_CK_ON) is disabled during FXP ownership.
 * True black 0x0000 renders faithfully with zero nonkey() substitution. */

static inline uint16_t blend_rgb565(uint16_t dst, uint16_t src, uint8_t alpha)
{
    if (alpha == 0u)
        return dst;
    if (alpha == 255u)
        return src;
    uint32_t a = ((uint32_t)alpha + 4u) >> 3; /* 0..32 */
    if (a > 32u) a = 32u;
    uint32_t d = (uint32_t)dst;
    uint32_t s = (uint32_t)src;
    /* Expand RGB565 into 32-bit 00000ggg_ggg00000_rrrrr000_000bbbbb */
    d = (d | (d << 16)) & 0x07E0F81Fu;
    s = (s | (s << 16)) & 0x07E0F81Fu;
    uint32_t res = ((((s - d) * a) >> 5) + d) & 0x07E0F81Fu;
    return (uint16_t)(res | (res >> 16));
}

static inline uint16_t lerp_rgb565(uint16_t a, uint16_t b, int num, int den)
{
    if (den <= 0 || num <= 0) return a;
    if (num >= den) return b;
    uint32_t alpha = (uint32_t)((num * 255) / den);
    return blend_rgb565(a, b, (uint8_t)alpha);
}

static inline void put_px(struct fxp_surface *s, int x, int y, uint16_t color)
{
    if ((unsigned)x < s->width && (unsigned)y < s->height)
        ((uint16_t *)s->pixels)[y * s->stride_px + x] = color;
}

static inline void blend_px(struct fxp_surface *s, int x, int y, uint16_t color, uint8_t alpha)
{
    if ((unsigned)x < s->width && (unsigned)y < s->height) {
        uint16_t *p = &((uint16_t *)s->pixels)[y * s->stride_px + x];
        *p = blend_rgb565(*p, color, alpha);
    }
}

void fxp_gfx_fill_rect(struct fxp_surface *s, int x, int y, int w, int h, uint16_t color)
{
    if (!s || !s->pixels || w <= 0 || h <= 0)
        return;
    int x1 = x + w;
    int y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > (int)s->width) x1 = (int)s->width;
    if (y1 > (int)s->height) y1 = (int)s->height;
    if (x >= x1 || y >= y1)
        return;

    const uint32_t color32 = ((uint32_t)color << 16) | (uint32_t)color;
    uint16_t *fb = (uint16_t *)s->pixels;
#ifdef __ARM_NEON
    const uint16x8_t vcol = vdupq_n_u16(color);
#endif
    for (int py = y; py < y1; ++py) {
        uint16_t *p = fb + py * s->stride_px + x;
        int cnt = x1 - x;
        if (cnt > 0 && (((uintptr_t)p) & 2u)) {
            *p++ = color;
            --cnt;
        }
#ifdef __ARM_NEON
        while (cnt >= 8) {
            vst1q_u16(p, vcol);
            p += 8;
            cnt -= 8;
        }
#endif
        uint32_t *p32 = (uint32_t *)p;
        while (cnt >= 2) {
            *p32++ = color32;
            cnt -= 2;
        }
        if (cnt > 0)
            *((uint16_t *)p32) = color;
    }
}

void fxp_gfx_blend_rect(struct fxp_surface *s, int x, int y, int w, int h, uint16_t color, uint8_t alpha255)
{
    if (!s || !s->pixels || w <= 0 || h <= 0 || alpha255 == 0u)
        return;
    if (alpha255 == 255u) {
        fxp_gfx_fill_rect(s, x, y, w, h, color);
        return;
    }
    int x1 = x + w;
    int y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > (int)s->width) x1 = (int)s->width;
    if (y1 > (int)s->height) y1 = (int)s->height;
    if (x >= x1 || y >= y1)
        return;

    uint16_t *fb = (uint16_t *)s->pixels;
    uint32_t a = ((uint32_t)alpha255 + 4u) >> 3;
    if (a > 32u) a = 32u;
    uint32_t sr = (color >> 11) & 0x1Fu;
    uint32_t sg = (color >> 5) & 0x3Fu;
    uint32_t sb = color & 0x1Fu;

    for (int py = y; py < y1; ++py) {
        uint16_t *p = fb + py * s->stride_px + x;
        int cnt = x1 - x;
        for (int i = 0; i < cnt; ++i) {
            uint32_t d = p[i];
            uint32_t dr = (d >> 11) & 0x1Fu;
            uint32_t dg = (d >> 5) & 0x3Fu;
            uint32_t db = d & 0x1Fu;
            uint32_t rr = dr + (((int32_t)(sr - dr) * (int32_t)a) >> 5);
            uint32_t rg = dg + (((int32_t)(sg - dg) * (int32_t)a) >> 5);
            uint32_t rb = db + (((int32_t)(sb - db) * (int32_t)a) >> 5);
            p[i] = (uint16_t)((rr << 11) | (rg << 5) | rb);
        }
    }
}

void fxp_gfx_hline(struct fxp_surface *s, int x, int y, int w, uint16_t color)
{
    fxp_gfx_fill_rect(s, x, y, w, 1, color);
}

void fxp_gfx_vline(struct fxp_surface *s, int x, int y, int h, uint16_t color)
{
    fxp_gfx_fill_rect(s, x, y, 1, h, color);
}

void fxp_gfx_rect(struct fxp_surface *s, int x, int y, int w, int h, uint16_t color)
{
    if (w <= 0 || h <= 0)
        return;
    fxp_gfx_hline(s, x, y, w, color);
    fxp_gfx_hline(s, x, y + h - 1, w, color);
    fxp_gfx_vline(s, x, y, h, color);
    fxp_gfx_vline(s, x + w - 1, y, h, color);
}

void fxp_gfx_round_card(struct fxp_surface *s, int x, int y, int w, int h, int rad,
                        uint16_t c_top, uint16_t c_bot, uint16_t c_border, int glow)
{
    if (!s || !s->pixels || w <= 0 || h <= 0)
        return;
    if (rad < 0) rad = 0;
    if (rad * 2 > w) rad = w / 2;
    if (rad * 2 > h) rad = h / 2;

    const int r2 = rad * rad;
    for (int row = 0; row < h; ++row) {
        int inset = 0;
        if (rad > 0) {
            int dy = 0;
            if (row < rad)
                dy = rad - row;
            else if (row >= h - rad)
                dy = row - (h - 1 - rad);
            if (dy > 0) {
                while ((rad - inset) * (rad - inset) + dy * dy > r2 && inset < rad)
                    ++inset;
            }
        }
        int rx = x + inset;
        int rw = w - 2 * inset;
        if (rw <= 0)
            continue;
        uint16_t fill = (c_top == c_bot) ? c_top : lerp_rgb565(c_top, c_bot, row, h > 1 ? h - 1 : 1);
        fxp_gfx_fill_rect(s, rx, y + row, rw, 1, fill);
        if (row == 0 || row == h - 1) {
            fxp_gfx_fill_rect(s, rx, y + row, rw, 1, c_border);
        } else {
            put_px(s, rx, y + row, c_border);
            put_px(s, rx + rw - 1, y + row, c_border);
            if (glow && row == 1 && rw > 2)
                fxp_gfx_blend_rect(s, rx + 1, y + 1, rw - 2, 1, 0xFFFFu, 64u);
        }
    }
}

static size_t gfx_strlen(const char *s)
{
    size_t n = 0u;
    while (s && s[n])
        ++n;
    return n;
}

void fxp_gfx_pill(struct fxp_surface *s, int x, int y, int w, int h, const char *lbl,
                  uint16_t accent, int active)
{
    if (!s || !s->pixels || w <= 0 || h <= 0)
        return;
    int rad = (h >= 12) ? (h / 2) : 2;
    uint16_t c_top = active ? accent : (uint16_t)FXP_COL_PANEL_ALT;
    uint16_t c_bot = active ? blend_rgb565(accent, 0x0000u, 72u) : (uint16_t)FXP_COL_PANEL;
    uint16_t border = active ? 0xFFFFu : accent;
    fxp_gfx_round_card(s, x, y, w, h, rad, c_top, c_bot, border, active);
    if (lbl && lbl[0]) {
        int len = (int)gfx_strlen(lbl);
        int tx = x + (w - len * 8) / 2;
        int ty = y + (h - 14) / 2;
        if (tx < x + 3) tx = x + 3;
        fxp_gfx_text(s, tx, ty, lbl, 14u, active ? (uint16_t)FXP_COL_TEXT : accent,
                     c_top, FXP_GFX_TRANSPARENT);
    }
}

void fxp_gfx_line(struct fxp_surface *s, int x0, int y0, int x1, int y1, uint16_t color)
{
    if (!s || !s->pixels)
        return;
    int dx = x1 - x0;
    int dy = y1 - y0;
    int sx = dx >= 0 ? 1 : -1;
    int sy = dy >= 0 ? 1 : -1;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    int err = (dx > dy ? dx : -dy) / 2;

    for (;;) {
        put_px(s, x0, y0, color);
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = err;
        if (e2 > -dx) {
            err -= dy;
            x0 += sx;
        }
        if (e2 < dy) {
            err += dx;
            y0 += sy;
        }
    }
}

void fxp_gfx_aa_line(struct fxp_surface *s, float x0, float y0, float x1, float y1, uint16_t color, uint8_t alpha255)
{
    if (!s || !s->pixels || alpha255 == 0u || s->width == 0u || s->height == 0u)
        return;
    /* Reject NaN / Inf / wildly out-of-range coordinates so the raster loop is always bounded. */
    if (!(x0 >= -4096.0f && x0 <= 4096.0f && y0 >= -4096.0f && y0 <= 4096.0f &&
          x1 >= -4096.0f && x1 <= 4096.0f && y1 >= -4096.0f && y1 <= 4096.0f))
        return;
    float dx = x1 - x0;
    float dy = y1 - y0;
    float adx = dx < 0.0f ? -dx : dx;
    float ady = dy < 0.0f ? -dy : dy;
    int steep = ady > adx;
    if (steep) {
        float t = x0; x0 = y0; y0 = t;
        t = x1; x1 = y1; y1 = t;
    }
    if (x0 > x1) {
        float t = x0; x0 = x1; x1 = t;
        t = y0; y0 = y1; y1 = t;
    }
    dx = x1 - x0;
    dy = y1 - y0;
    float grad = (dx > 1e-4f) ? (dy / dx) : 0.0f;

    int max_x = (int)(steep ? s->height : s->width) - 1;
    int ix0 = (int)(x0 + 0.5f);
    int ix1 = (int)(x1 + 0.5f);
    if (ix1 < 0 || ix0 > max_x)
        return;
    if (ix0 < 0) ix0 = 0;
    if (ix1 > max_x) ix1 = max_x;
    float intery = y0 + grad * ((float)ix0 - x0);
    for (int x = ix0; x <= ix1; ++x) {
        int iy = (int)intery;
        if (intery < 0.0f && (float)iy > intery) --iy;
        float frac = intery - (float)iy;
        uint8_t a0 = (uint8_t)((1.0f - frac) * (float)alpha255);
        uint8_t a1 = (uint8_t)(frac * (float)alpha255);
        if (steep) {
            blend_px(s, iy, x, color, a0);
            blend_px(s, iy + 1, x, color, a1);
        } else {
            blend_px(s, x, iy, color, a0);
            blend_px(s, x, iy + 1, color, a1);
        }
        intery += grad;
    }
}

void fxp_gfx_aa_dot(struct fxp_surface *s, float cx, float cy, float radius, uint16_t color, uint8_t alpha255)
{
    if (!s || !s->pixels || radius <= 0.0f || alpha255 == 0u)
        return;
    int x0 = (int)(cx - radius - 1.0f);
    int x1 = (int)(cx + radius + 1.0f);
    int y0 = (int)(cy - radius - 1.0f);
    int y1 = (int)(cy + radius + 1.0f);
    float r_inner = radius - 0.5f;
    if (r_inner < 0.0f) r_inner = 0.0f;
    float r_outer = radius + 0.5f;
    float r_in2 = r_inner * r_inner;
    float r_out2 = r_outer * r_outer;
    float span = r_out2 - r_in2;
    if (span < 0.25f) span = 0.25f;

    for (int py = y0; py <= y1; ++py) {
        float dy = (float)py - cy;
        for (int px = x0; px <= x1; ++px) {
            float dx = (float)px - cx;
            float d2 = dx * dx + dy * dy;
            if (d2 <= r_in2) {
                blend_px(s, px, py, color, alpha255);
            } else if (d2 < r_out2) {
                float cov = (r_out2 - d2) / span;
                uint8_t a = (uint8_t)(cov * (float)alpha255);
                blend_px(s, px, py, color, a);
            }
        }
    }
}

void fxp_gfx_text(struct fxp_surface *s, int x, int y, const char *txt,
                  uint8_t font_px, uint16_t fg, uint16_t bg, uint32_t gfx_flags)
{
    if (!s || !s->pixels || !txt)
        return;
    int opaque = ((gfx_flags & FXP_GFX_TRANSPARENT) == 0u);

    /* Supported sizes: 12, 14, 16, 20, 24 */
    int target_w = 8;
    int target_h = 14;
    if (font_px <= 12u) {
        target_w = 7;
        target_h = 12;
    } else if (font_px <= 14u) {
        target_w = 8;
        target_h = 14;
    } else if (font_px <= 18u) {
        target_w = 9;
        target_h = 16;
    } else if (font_px <= 22u) {
        target_w = 12;
        target_h = 20;
    } else {
        target_w = 16;
        target_h = 24;
    }

    int cx = x;
    if (target_w == 8 && target_h == 14) {
        for (const char *p = txt; *p; ++p) {
            unsigned char ch = (unsigned char)*p;
            if (ch < 0x20u || ch > 0x7Fu)
                ch = '?';
            const uint8_t *glyph = fxp_font8x14[ch - 0x20u];
            for (int row = 0; row < 14; ++row) {
                uint8_t bits = glyph[row];
                for (int col = 0; col < 8; ++col) {
                    int on = (bits & (0x80u >> col)) != 0;
                    if (on)
                        put_px(s, cx + col, y + row, fg);
                    else if (opaque)
                        put_px(s, cx + col, y + row, bg);
                }
            }
            cx += 8;
        }
        return;
    }

    const uint32_t sx_step = (8u << 16) / (uint32_t)target_w;
    const uint32_t sy_step = (14u << 16) / (uint32_t)target_h;
    for (const char *p = txt; *p; ++p) {
        unsigned char ch = (unsigned char)*p;
        if (ch < 0x20u || ch > 0x7Fu)
            ch = '?';
        const uint8_t *glyph = fxp_font8x14[ch - 0x20u];
        uint32_t sy = 0u;
        for (int row = 0; row < target_h; ++row) {
            uint8_t bits = glyph[sy >> 16];
            uint32_t sx = 0u;
            for (int col = 0; col < target_w; ++col) {
                int on = (bits & (0x80u >> (sx >> 16))) != 0;
                if (on)
                    put_px(s, cx + col, y + row, fg);
                else if (opaque)
                    put_px(s, cx + col, y + row, bg);
                sx += sx_step;
            }
            sy += sy_step;
        }
        cx += target_w;
    }
}

/* Zero-division 16.16 fixed-point scaled blit + NEON 1:1 fast copy */
void fxp_gfx_blit_rgb565(struct fxp_surface *dst, int dx, int dy, int dw, int dh,
                         const uint16_t *src, int sw, int sh)
{
    if (!dst || !dst->pixels || !src || dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0)
        return;
    uint16_t *fb = (uint16_t *)dst->pixels;
    if (sw == dw && sh == dh) {
        int col0 = (dx < 0) ? -dx : 0;
        int col1 = dw;
        if (dx + col1 > (int)dst->width)
            col1 = (int)dst->width - dx;
        if (col0 >= col1)
            return;
        int row0 = (dy < 0) ? -dy : 0;
        int row1 = dh;
        if (dy + row1 > (int)dst->height)
            row1 = (int)dst->height - dy;
        for (int row = row0; row < row1; ++row) {
            const uint16_t *sp = src + row * sw + col0;
            uint16_t *dp = fb + (dy + row) * dst->stride_px + dx + col0;
            int cnt = col1 - col0;
#ifdef __ARM_NEON
            while (cnt >= 8) {
                uint16x8_t v = vld1q_u16(sp);
                vst1q_u16(dp, v);
                sp += 8;
                dp += 8;
                cnt -= 8;
            }
#endif
            if ((((uintptr_t)sp ^ (uintptr_t)dp) & 2u) == 0u) {
                if (cnt > 0 && (((uintptr_t)dp) & 2u)) {
                    *dp++ = *sp++;
                    --cnt;
                }
                const uint32_t *sp32 = (const uint32_t *)sp;
                uint32_t *dp32 = (uint32_t *)dp;
                while (cnt >= 2) {
                    *dp32++ = *sp32++;
                    cnt -= 2;
                }
                if (cnt > 0)
                    *((uint16_t *)dp32) = *((const uint16_t *)sp32);
            } else {
                while (cnt-- > 0)
                    *dp++ = *sp++;
            }
        }
        return;
    }

    int row0 = (dy < 0) ? -dy : 0;
    int row1 = dh;
    if (dy + row1 > (int)dst->height)
        row1 = (int)dst->height - dy;
    int col0 = (dx < 0) ? -dx : 0;
    int col1 = dw;
    if (dx + col1 > (int)dst->width)
        col1 = (int)dst->width - dx;
    if (row0 >= row1 || col0 >= col1)
        return;

    const uint32_t step_x = (uint32_t)(((uint64_t)sw << 16) / (uint64_t)dw);
    const uint32_t step_y = (uint32_t)(((uint64_t)sh << 16) / (uint64_t)dh);
    uint32_t y_pos = (uint32_t)row0 * step_y;
    const uint32_t x_pos_init = (uint32_t)col0 * step_x;

    for (int row = row0; row < row1; ++row) {
        const uint16_t *srow = src + (y_pos >> 16) * sw;
        uint16_t *drow = fb + (dy + row) * dst->stride_px + dx;
        uint32_t x_pos = x_pos_init;
        for (int col = col0; col < col1; ++col) {
            drow[col] = srow[x_pos >> 16];
            x_pos += step_x;
        }
        y_pos += step_y;
    }
}

static uint16_t indexed8_color(uint8_t v)
{
    unsigned r, g, b;
    if (v < 48u) {
        r = 0u;
        g = v / 2u;
        b = (unsigned)v * 3u;
    } else if (v < 112u) {
        unsigned t = (unsigned)(v - 48u);
        r = 0u;
        g = 24u + t * 3u;
        b = 144u + (t * 111u) / 64u;
    } else if (v < 176u) {
        unsigned t = (unsigned)(v - 112u);
        r = t * 4u;
        g = 216u + (t * 39u) / 64u;
        b = 255u - t * 4u;
    } else if (v < 232u) {
        unsigned t = (unsigned)(v - 176u);
        r = 255u;
        g = 255u - (t * 200u) / 56u;
        b = 0u;
    } else {
        unsigned t = (unsigned)(v - 232u);
        r = 255u;
        g = 55u + t * 8u;
        b = t * 10u;
    }
    if (r > 255u) r = 255u;
    if (g > 255u) g = 255u;
    if (b > 255u) b = 255u;
    return FXP_RGB565(r, g, b);
}

void fxp_gfx_blit_indexed8(struct fxp_surface *dst, int dx, int dy, int dw, int dh,
                           const uint8_t *src, int sw, int sh)
{
    if (!dst || !dst->pixels || !src || dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0)
        return;
    uint16_t *fb = (uint16_t *)dst->pixels;
    int row0 = (dy < 0) ? -dy : 0;
    int row1 = dh;
    if (dy + row1 > (int)dst->height)
        row1 = (int)dst->height - dy;
    int col0 = (dx < 0) ? -dx : 0;
    int col1 = dw;
    if (dx + col1 > (int)dst->width)
        col1 = (int)dst->width - dx;
    if (row0 >= row1 || col0 >= col1)
        return;

    if (sw == dw && sh == dh) {
        for (int row = row0; row < row1; ++row) {
            const uint8_t *sp = src + row * sw + col0;
            uint16_t *dp = fb + (dy + row) * dst->stride_px + dx + col0;
            int cnt = col1 - col0;
            while (cnt-- > 0)
                *dp++ = indexed8_color(*sp++);
        }
        return;
    }

    const uint32_t step_x = (uint32_t)(((uint64_t)sw << 16) / (uint64_t)dw);
    const uint32_t step_y = (uint32_t)(((uint64_t)sh << 16) / (uint64_t)dh);
    uint32_t y_pos = (uint32_t)row0 * step_y;
    const uint32_t x_pos_init = (uint32_t)col0 * step_x;

    for (int row = row0; row < row1; ++row) {
        const uint8_t *srow = src + (y_pos >> 16) * sw;
        uint16_t *drow = fb + (dy + row) * dst->stride_px + dx;
        uint32_t x_pos = x_pos_init;
        for (int col = col0; col < col1; ++col) {
            drow[col] = indexed8_color(srow[x_pos >> 16]);
            x_pos += step_x;
        }
        y_pos += step_y;
    }
}

/* Bilinear RGB565 scaling with ZERO divisions inside inner loops */
void fxp_gfx_blit_bilinear_rgb565(struct fxp_surface *dst_surf, int dx, int dy, int dw, int dh,
                                  const uint16_t *src, int sw, int sh)
{
    if (!dst_surf || !dst_surf->pixels || !src || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0)
        return;
    const uint32_t step_x = (sw > 1 && dw > 1) ? (uint32_t)((((uint64_t)(sw - 1)) << 16) / (uint64_t)(dw - 1)) : 0u;
    const uint32_t step_y = (sh > 1 && dh > 1) ? (uint32_t)((((uint64_t)(sh - 1)) << 16) / (uint64_t)(dh - 1)) : 0u;

    int row0 = (dy < 0) ? -dy : 0;
    int row1 = dh;
    if (dy + row1 > (int)dst_surf->height) row1 = (int)dst_surf->height - dy;
    int col0 = (dx < 0) ? -dx : 0;
    int col1 = dw;
    if (dx + col1 > (int)dst_surf->width) col1 = (int)dst_surf->width - dx;
    if (row0 >= row1 || col0 >= col1)
        return;

    uint16_t *fb = (uint16_t *)dst_surf->pixels;
    uint32_t y_fp = (uint32_t)row0 * step_y;
    const uint32_t x_fp_init = (uint32_t)col0 * step_x;
    for (int row = row0; row < row1; ++row) {
        int sy0 = (int)(y_fp >> 16);
        int sy1 = (sy0 + 1 < sh) ? (sy0 + 1) : sy0;
        uint32_t fy = (y_fp >> 8) & 0xFFu;
        uint32_t ify = 256u - fy;
        const uint16_t *r0 = src + sy0 * sw;
        const uint16_t *r1 = src + sy1 * sw;
        uint16_t *out = fb + (dy + row) * dst_surf->stride_px + dx;

        uint32_t x_fp = x_fp_init;
        for (int col = col0; col < col1; ++col) {
            int sx0 = (int)(x_fp >> 16);
            int sx1 = (sx0 + 1 < sw) ? (sx0 + 1) : sx0;
            uint32_t fx = (x_fp >> 8) & 0xFFu;
            uint32_t ifx = 256u - fx;

            uint32_t w00 = (ifx * ify) >> 8;
            uint32_t w01 = (fx * ify) >> 8;
            uint32_t w10 = (ifx * fy) >> 8;
            uint32_t w11 = (fx * fy) >> 8;

            uint16_t p00 = r0[sx0], p01 = r0[sx1];
            uint16_t p10 = r1[sx0], p11 = r1[sx1];

            uint32_t r = ((p00 >> 11) * w00 + (p01 >> 11) * w01 +
                          (p10 >> 11) * w10 + (p11 >> 11) * w11) >> 8;
            uint32_t g = (((p00 >> 5) & 0x3Fu) * w00 + ((p01 >> 5) & 0x3Fu) * w01 +
                          ((p10 >> 5) & 0x3Fu) * w10 + ((p11 >> 5) & 0x3Fu) * w11) >> 8;
            uint32_t b = ((p00 & 0x1Fu) * w00 + (p01 & 0x1Fu) * w01 +
                          (p10 & 0x1Fu) * w10 + (p11 & 0x1Fu) * w11) >> 8;
            if (r > 31u) r = 31u;
            if (g > 63u) g = 63u;
            if (b > 31u) b = 31u;
            out[col] = (uint16_t)((r << 11) | (g << 5) | b);
            x_fp += step_x;
        }
        y_fp += step_y;
    }
}

void fxp_gfx_scale_bilinear_rgb565(const uint16_t *src, int sw, int sh, uint16_t *dst, int dw, int dh)
{
    if (!src || !dst || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0)
        return;
    struct fxp_surface s = { dst, (uint16_t)dw, (uint16_t)dh, (uint16_t)dw, FXP_FMT_RGB565, 0 };
    fxp_gfx_blit_bilinear_rgb565(&s, 0, 0, dw, dh, src, sw, sh);
}

void fxp_gfx_ycbcr_to_rgb565(const uint8_t *y, const uint8_t *cb, const uint8_t *cr, uint16_t *dst, uint32_t n)
{
    if (!y || !cb || !cr || !dst)
        return;
    for (uint32_t i = 0u; i < n; ++i) {
        int32_t Y = (int32_t)y[i];
        int32_t U = (int32_t)cb[i] - 128;
        int32_t V = (int32_t)cr[i] - 128;
        int32_t R = Y + ((359 * V + 128) >> 8);
        int32_t G = Y - ((88 * U + 183 * V + 128) >> 8);
        int32_t B = Y + ((454 * U + 128) >> 8);
        if (R < 0) R = 0; else if (R > 255) R = 255;
        if (G < 0) G = 0; else if (G > 255) G = 255;
        if (B < 0) B = 0; else if (B > 255) B = 255;
        dst[i] = FXP_RGB565(R, G, B);
    }
}

void fxp_gfx_rgb565_to_ycbcr(const uint16_t *src, uint8_t *y, uint8_t *cb, uint8_t *cr, uint32_t n)
{
    if (!src || !y || !cb || !cr)
        return;
    for (uint32_t i = 0u; i < n; ++i) {
        uint16_t p = src[i];
        int32_t R = (int32_t)(((p >> 11) & 0x1Fu) * 255u / 31u);
        int32_t G = (int32_t)(((p >> 5) & 0x3Fu) * 255u / 63u);
        int32_t B = (int32_t)((p & 0x1Fu) * 255u / 31u);
        int32_t Y = ((77 * R + 150 * G + 29 * B + 128) >> 8);
        int32_t U = 128 + ((-43 * R - 85 * G + 128 * B + 128) >> 8);
        int32_t V = 128 + ((128 * R - 107 * G - 21 * B + 128) >> 8);
        y[i]  = (uint8_t)(Y < 0 ? 0 : (Y > 255 ? 255 : Y));
        cb[i] = (uint8_t)(U < 0 ? 0 : (U > 255 ? 255 : U));
        cr[i] = (uint8_t)(V < 0 ? 0 : (V > 255 ? 255 : V));
    }
}

void fxp_gfx_rgb565_to_bgr888(const uint16_t *src, uint8_t *dst_bgr, uint32_t n)
{
    if (!src || !dst_bgr)
        return;
    for (uint32_t i = 0u; i < n; ++i) {
        uint16_t p = src[i];
        uint32_t r5 = (p >> 11) & 0x1Fu;
        uint32_t g6 = (p >> 5) & 0x3Fu;
        uint32_t b5 = p & 0x1Fu;
        dst_bgr[3u * i + 0u] = (uint8_t)((b5 << 3) | (b5 >> 2));
        dst_bgr[3u * i + 1u] = (uint8_t)((g6 << 2) | (g6 >> 4));
        dst_bgr[3u * i + 2u] = (uint8_t)((r5 << 3) | (r5 >> 2));
    }
}

void fxp_gfx_rgb888_to_rgb565(const uint8_t *src_rgb, uint16_t *dst, uint32_t n)
{
    if (!src_rgb || !dst)
        return;
    for (uint32_t i = 0u; i < n; ++i) {
        dst[i] = FXP_RGB565(src_rgb[3u * i + 0u], src_rgb[3u * i + 1u], src_rgb[3u * i + 2u]);
    }
}

void fxp_gfx_blit_icon4bpp(struct fxp_surface *dst, int dx, int dy, int scale,
                           const uint16_t palette[16], const uint8_t *packed_24x24)
{
    if (!dst || !dst->pixels || !palette || !packed_24x24 || scale <= 0)
        return;
    for (int y = 0; y < 24; ++y) {
        for (int x = 0; x < 24; ++x) {
            uint8_t b = packed_24x24[y * 12 + (x >> 1)];
            uint8_t idx = (x & 1) ? (b & 0x0Fu) : (b >> 4);
            uint16_t c = palette[idx];
            if (scale == 1)
                put_px(dst, dx + x, dy + y, c);
            else
                fxp_gfx_fill_rect(dst, dx + x * scale, dy + y * scale, scale, scale, c);
        }
    }
}

void fxp_gfx_bind_table(struct fxp_gfx_ops *gfx)
{
    if (!gfx)
        return;
    gfx->fill_rect             = fxp_gfx_fill_rect;
    gfx->blend_rect            = fxp_gfx_blend_rect;
    gfx->rect                  = fxp_gfx_rect;
    gfx->round_card            = fxp_gfx_round_card;
    gfx->pill                  = fxp_gfx_pill;
    gfx->line                  = fxp_gfx_line;
    gfx->aa_line               = fxp_gfx_aa_line;
    gfx->aa_dot                = fxp_gfx_aa_dot;
    gfx->text                  = fxp_gfx_text;
    gfx->blit_rgb565           = fxp_gfx_blit_rgb565;
    gfx->blit_indexed8         = fxp_gfx_blit_indexed8;
    gfx->scale_bilinear_rgb565 = fxp_gfx_scale_bilinear_rgb565;
    gfx->blit_bilinear_rgb565  = fxp_gfx_blit_bilinear_rgb565;
    gfx->ycbcr_to_rgb565       = fxp_gfx_ycbcr_to_rgb565;
    gfx->rgb565_to_ycbcr       = fxp_gfx_rgb565_to_ycbcr;
    gfx->rgb565_to_bgr888      = fxp_gfx_rgb565_to_bgr888;
    gfx->rgb888_to_rgb565      = fxp_gfx_rgb888_to_rgb565;
}
