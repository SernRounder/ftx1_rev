#ifndef FXP_GFX_H
#define FXP_GFX_H

#include "../include/fxp_sdk.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const uint8_t fxp_font8x14[96][14];

void fxp_gfx_fill_rect(struct fxp_surface *s, int x, int y, int w, int h, uint16_t color);
void fxp_gfx_blend_rect(struct fxp_surface *s, int x, int y, int w, int h, uint16_t color, uint8_t alpha255);
void fxp_gfx_rect(struct fxp_surface *s, int x, int y, int w, int h, uint16_t color);
void fxp_gfx_hline(struct fxp_surface *s, int x, int y, int w, uint16_t color);
void fxp_gfx_vline(struct fxp_surface *s, int x, int y, int h, uint16_t color);
void fxp_gfx_round_card(struct fxp_surface *s, int x, int y, int w, int h, int rad,
                        uint16_t c_top, uint16_t c_bot, uint16_t c_border, int glow);
void fxp_gfx_pill(struct fxp_surface *s, int x, int y, int w, int h, const char *lbl,
                  uint16_t accent, int active);
void fxp_gfx_line(struct fxp_surface *s, int x0, int y0, int x1, int y1, uint16_t color);
void fxp_gfx_aa_line(struct fxp_surface *s, float x0, float y0, float x1, float y1, uint16_t color, uint8_t alpha255);
void fxp_gfx_aa_dot(struct fxp_surface *s, float cx, float cy, float radius, uint16_t color, uint8_t alpha255);
void fxp_gfx_text(struct fxp_surface *s, int x, int y, const char *txt,
                  uint8_t font_px, uint16_t fg, uint16_t bg, uint32_t gfx_flags);
void fxp_gfx_blit_rgb565(struct fxp_surface *dst, int dx, int dy, int dw, int dh,
                         const uint16_t *src, int sw, int sh);
void fxp_gfx_blit_indexed8(struct fxp_surface *dst, int dx, int dy, int dw, int dh,
                           const uint8_t *src, int sw, int sh);
void fxp_gfx_scale_bilinear_rgb565(const uint16_t *src, int sw, int sh, uint16_t *dst, int dw, int dh);
void fxp_gfx_blit_bilinear_rgb565(struct fxp_surface *dst, int dx, int dy, int dw, int dh,
                                  const uint16_t *src, int sw, int sh);
void fxp_gfx_ycbcr_to_rgb565(const uint8_t *y, const uint8_t *cb, const uint8_t *cr, uint16_t *dst, uint32_t n);
void fxp_gfx_rgb565_to_ycbcr(const uint16_t *src, uint8_t *y, uint8_t *cb, uint8_t *cr, uint32_t n);
void fxp_gfx_rgb565_to_bgr888(const uint16_t *src, uint8_t *dst_bgr, uint32_t n);
void fxp_gfx_rgb888_to_rgb565(const uint8_t *src_rgb, uint16_t *dst, uint32_t n);
void fxp_gfx_blit_icon4bpp(struct fxp_surface *dst, int dx, int dy, int scale,
                           const uint16_t palette[16], const uint8_t *packed_24x24);

void fxp_gfx_bind_table(struct fxp_gfx_ops *gfx);

#ifdef __cplusplus
}
#endif

#endif /* FXP_GFX_H */
