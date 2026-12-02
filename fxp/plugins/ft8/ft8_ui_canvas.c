#include "ft8_app.h"

static uint16_t rgb888_to_565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
}

void ft8_ui_init_lut(uint16_t lut[256])
{
    for (int i = 0; i < 256; ++i) {
        uint8_t r = 0u, g = 0u, b = 0u;
        if (i < 64) {
            r = (uint8_t)(4 + (i * 12) / 64);
            g = (uint8_t)(8 + (i * 40) / 64);
            b = (uint8_t)(24 + (i * 120) / 64);
        } else if (i < 128) {
            int k = i - 64;
            r = (uint8_t)(16 - (k * 8) / 64);
            g = (uint8_t)(48 + (k * 140) / 64);
            b = (uint8_t)(144 + (k * 80) / 64);
        } else if (i < 192) {
            int k = i - 128;
            r = (uint8_t)(8 + (k * 235) / 64);
            g = (uint8_t)(188 + (k * 45) / 64);
            b = (uint8_t)(224 - (k * 190) / 64);
        } else {
            int k = i - 192;
            r = 255u;
            g = (uint8_t)(233 + (k * 22) / 64);
            b = (uint8_t)(34 + (k * 221) / 64);
        }
        lut[i] = rgb888_to_565(r, g, b);
    }
}

static char *fmt_u32_pad(char *p, uint32_t v, int width)
{
    char tmp[12];
    int n = 0;
    do {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v && n < 12);
    while (n < width) tmp[n++] = '0';
    while (n > 0) *p++ = tmp[--n];
    *p = '\0';
    return p;
}

static char *fmt_i32_pad(char *p, int32_t v, int plus_sign)
{
    if (v < 0) {
        *p++ = '-';
        v = -v;
    } else if (plus_sign) {
        *p++ = '+';
    }
    return fmt_u32_pad(p, (uint32_t)v, 2);
}

static int in_rect(int x, int y, int rx, int ry, int rw, int rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

/* Bitmap sizes and cell widths provided by the FXP v2 canvas. */
enum { FONT_COMPACT = 16, FONT_BODY = 20, FONT_LARGE = 24 };

static int draw_text_box_w(struct fxp_surface *dst, int x, int y, int w, int h,
                           const char *txt, int font, uint16_t fg, int center)
{
    if (!txt || !*txt || w <= 0 || h < FONT_COMPACT)
        return 0;
    size_t len = fxp_rt_strlen(txt);
    if (font == FONT_LARGE && (h < FONT_LARGE || len * 16u > (size_t)w))
        font = FONT_BODY;
    if (font == FONT_BODY && (h < FONT_BODY || len * 12u > (size_t)w))
        font = FONT_COMPACT;
    int advance = font == FONT_LARGE ? 16 : (font == FONT_BODY ? 12 : 9);
    size_t cells = (size_t)(w / advance);
    char clipped[FXP_SCREEN_W / 9 + 1];
    if (len > cells) {
        if (cells <= 3u)
            return 0;
        fxp_rt_memcpy(clipped, txt, cells - 3u);
        fxp_rt_memcpy(clipped + cells - 3u, "...", 4u);
        txt = clipped;
        len = cells;
    }
    if (center)
        x += (w - (int)len * advance) / 2;
    K->gfx.text(dst, x, y + (h - font) / 2, txt, (uint8_t)font, fg, 0u, FXP_GFX_TRANSPARENT);
    return (int)len * advance;
}

static void draw_text_box(struct fxp_surface *dst, int x, int y, int w, int h,
                          const char *txt, int font, uint16_t fg, int center)
{
    (void)draw_text_box_w(dst, x, y, w, h, txt, font, fg, center);
}

static void draw_label(struct fxp_surface *dst, int x, int y, int w, int h,
                       const char *label, uint16_t fg)
{
    draw_text_box(dst, x, y, w, h, label, FONT_BODY, fg, 0);
}

static void draw_btn(struct fxp_surface *dst, int x, int y, int w, int h,
                     const char *lbl, uint16_t bg, uint16_t fg, uint16_t border, int active)
{
    K->gfx.round_card(dst, x, y, w, h, 4, bg, bg, active ? FXP_COL_FOCUS : border, active);
    draw_label(dst, x + 8, y, w - 16, h, lbl, fg);
}

static void draw_stepper(struct fxp_surface *dst, int x, int y, int w, int h,
                         const char *label, const char *val_str)
{
    K->gfx.round_card(dst, x, y, w, h, 4, FXP_COL_PANEL_ALT, FXP_COL_PANEL_ALT, FXP_COL_BORDER, 0);
    draw_label(dst, x + 8, y + 2, w - 16, 20, label, FXP_COL_MUTED);
    draw_btn(dst, x + 6, y + 22, 68, h - 28, "  -", FXP_COL_PANEL, FXP_COL_TEXT, FXP_COL_BORDER, 0);
    draw_text_box(dst, x + 74, y + 22, w - 148, h - 28, val_str, FONT_BODY, FXP_COL_FOCUS, 1);
    draw_btn(dst, x + w - 74, y + 22, 68, h - 28, "  +", FXP_COL_PANEL, FXP_COL_TEXT, FXP_COL_BORDER, 0);
}

static uint16_t row_fg_color(const struct ft8_rx_row *r)
{
    if (r->has_my) return FXP_COL_RED;
    if (r->worked) return FXP_COL_MUTED;
    if (r->is_new_grid_hot) return FXP_RGB565(255, 255, 192);
    if (r->is_cq) return FXP_COL_GREEN;
    return FXP_COL_TEXT;
}

static void draw_scrollbar(struct fxp_surface *dst, int x, int y, int h,
                           int total, int vis_rows, int scroll, int active)
{
    if (total <= vis_rows || h <= 4)
        return;
    K->gfx.fill_rect(dst, x, y, 3, h, FXP_COL_PANEL_ALT);
    int thumb_h = (h * vis_rows) / total;
    if (thumb_h < 16) thumb_h = 16;
    if (thumb_h > h) thumb_h = h;
    int max_sc = total - vis_rows;
    if (scroll < 0) scroll = 0;
    if (scroll > max_sc) scroll = max_sc;
    int thumb_y = y + ((h - thumb_h) * scroll) / max_sc;
    K->gfx.fill_rect(dst, x, thumb_y, 3, thumb_h, active ? FXP_COL_FOCUS : FXP_COL_BORDER);
}

static void draw_decode_row(struct fxp_surface *dst, int x, int y, int w, int h,
                            const struct ft8_rx_row *r, int selected)
{
    if (r->is_sep) {
        K->gfx.fill_rect(dst, x, y, w, h - 1, FXP_RGB565(18, 30, 46));
        int mid_y = y + (h - 1) / 2;
        int txt_w = (int)fxp_rt_strlen(r->text) * 9 + 12;
        int gap_l = x + (w - txt_w) / 2;
        int gap_r = gap_l + txt_w;
        if (gap_l > x + 6)
            K->gfx.line(dst, x + 6, mid_y, gap_l - 2, mid_y, FXP_COL_BORDER);
        if (gap_r < x + w - 6)
            K->gfx.line(dst, gap_r + 2, mid_y, x + w - 6, mid_y, FXP_COL_BORDER);
        draw_text_box(dst, x + 4, y, w - 8, h - 1, r->text, FONT_COMPACT, FXP_COL_AMBER, 1);
        return;
    }

    int hot = (r->is_new_grid_hot && !r->worked) ? 1 : 0;
    uint16_t bg = selected ? (hot ? FXP_RGB565(26, 78, 72) : FXP_RGB565(28, 52, 86))
                           : (hot ? FXP_RGB565(20, 68, 42) : FXP_COL_PANEL);
    K->gfx.fill_rect(dst, x, y, w, h - 1, bg);
    if (selected) {
        K->gfx.fill_rect(dst, x, y, w, 1, FXP_COL_FOCUS);
        K->gfx.fill_rect(dst, x, y + h - 2, w, 1, FXP_COL_FOCUS);
        K->gfx.fill_rect(dst, x, y, 2, h - 1, FXP_COL_FOCUS);
        K->gfx.fill_rect(dst, x + w - 1, y, 1, h - 1, FXP_COL_FOCUS);
    } else if (r->has_my) {
        K->gfx.fill_rect(dst, x, y + 2, 3, h - 5, FXP_COL_RED);
    } else if (hot) {
        K->gfx.fill_rect(dst, x, y + 1, 4, h - 3, FXP_COL_FOCUS);
    } else if (r->is_cq) {
        K->gfx.fill_rect(dst, x, y + 2, 3, h - 5, r->worked ? FXP_COL_MUTED : FXP_COL_GREEN);
    }

    /* Right-aligned country ISO-2 code + distance in km (compact 9 px font). */
    char meta[20];
    meta[0] = '\0';
    if (r->cc[0] && r->distance_km != FT8_DISTANCE_UNKNOWN)
        fxp_rt_snprintf(meta, sizeof(meta), "%s %ukm", r->cc, (unsigned)r->distance_km);
    else if (r->cc[0])
        fxp_rt_strlcpy(meta, r->cc, sizeof(meta));
    else if (r->distance_km != FT8_DISTANCE_UNKNOWN)
        fxp_rt_snprintf(meta, sizeof(meta), "%ukm", (unsigned)r->distance_km);

    int meta_w = (int)fxp_rt_strlen(meta) * 9;
    int text_w = w - 10 - (meta_w > 0 ? meta_w + 6 : 0);
    if (text_w < 60) text_w = 60;

    char line[FT8_MESSAGE_CHARS + 8];
    char *p = line;
    p = fmt_i32_pad(p, r->snr_db, 1);
    *p++ = ' ';
    size_t rem = sizeof(line) - (size_t)(p - line);
    fxp_rt_strlcpy(p, r->text, rem);

    int drawn_w = draw_text_box_w(dst, x + 6, y, text_w, h - 1, line, FONT_BODY, row_fg_color(r), 0);

    if (meta_w > 0 && x + w - 4 - meta_w > x + 6) {
        uint16_t mcol = r->worked ? FXP_COL_MUTED : (hot ? FXP_COL_FOCUS : FXP_COL_ACCENT);
        draw_text_box(dst, x + w - 4 - meta_w, y, meta_w, h - 1, meta, FONT_COMPACT, mcol, 0);
    }

    if (r->worked && drawn_w > 0) {
        int mid_y = y + (h - 1) / 2;
        int end_x = x + 6 + drawn_w;
        if (end_x > x + 6 + text_w)
            end_x = x + 6 + text_w;
        K->gfx.line(dst, x + 6, mid_y, end_x, mid_y, FXP_COL_MUTED);
    }
}

static void draw_topbar(struct fxp_surface *dst, const struct fxp_radio_state *rs, const struct fxp_datetime *dt)
{
    K->gfx.fill_rect(dst, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H, FXP_COL_TOPBAR);

    int is_tx = (rs->is_tx || S->tx_phase == FT8_TX_SENDING || S->tx_phase == FT8_TX_DRAINING);
    if (is_tx) {
        K->gfx.fill_rect(dst, 0, 0, 404, FXP_TOPBAR_H, FXP_RGB565(56, 14, 18));
        K->gfx.fill_rect(dst, 0, FXP_TOPBAR_H - 2, 404, 2, FXP_COL_RED);
    }

    const char *pill_txt = is_tx ? "TX" : (S->tx_phase == FT8_TX_ARMED ? "ARM" : "RX");
    uint16_t pill_col = is_tx ? FXP_COL_RED : (S->tx_phase == FT8_TX_ARMED ? FXP_COL_AMBER : FXP_COL_GREEN);
    uint16_t pill_fg  = is_tx ? FXP_COL_TEXT : FXP_COL_BLACK;
    K->gfx.fill_rect(dst, 6, 6, 42, 24, pill_col);
    draw_text_box(dst, 6, 6, 42, 24, pill_txt, FONT_BODY, pill_fg, 1);

    uint64_t disp_hz = (is_tx && rs->split_enabled && rs->tx_vfo_hz) ? rs->tx_vfo_hz : rs->vfo_a_hz;
    char fbuf[24];
    uint32_t mhz = (uint32_t)(disp_hz / 1000000ull);
    uint32_t khz = (uint32_t)((disp_hz / 1000ull) % 1000ull);
    uint32_t hz  = (uint32_t)(disp_hz % 1000ull);
    fxp_rt_snprintf(fbuf, sizeof(fbuf), "%u.%03u.%03u", (unsigned)mhz, (unsigned)khz, (unsigned)hz);
    draw_text_box(dst, 54, 0, 162, FXP_TOPBAR_H - (is_tx ? 2 : 0), fbuf, FONT_LARGE, FXP_COL_TEXT, 0);

    if (is_tx) {
        uint8_t po = 0u;
        uint16_t swr = 0u;
        int have_meter = (K->radio.get_tx_meter && K->radio.get_tx_meter(&po, &swr));

        char swr_lbl[12];
        uint16_t swr_fg = FXP_COL_MUTED;
        uint16_t swr_bd = FXP_COL_BORDER;
        if (have_meter && swr == 999u) {
            fxp_rt_strlcpy(swr_lbl, "SWR >9.9", sizeof(swr_lbl));
            swr_fg = FXP_COL_RED;
            swr_bd = FXP_COL_RED;
        } else if (have_meter && swr >= 100u) {
            fxp_rt_snprintf(swr_lbl, sizeof(swr_lbl), "SWR %u.%02u",
                            (unsigned)(swr / 100u), (unsigned)(swr % 100u));
            if (swr >= 250u) {
                swr_fg = FXP_COL_RED;
                swr_bd = FXP_COL_RED;
            } else if (swr >= 180u) {
                swr_fg = FXP_COL_AMBER;
                swr_bd = FXP_COL_AMBER;
            } else {
                swr_fg = FXP_COL_GREEN;
            }
        } else {
            fxp_rt_strlcpy(swr_lbl, "SWR --", sizeof(swr_lbl));
        }
        K->gfx.round_card(dst, 222, 4, 90, 27, 4, FXP_COL_PANEL, FXP_COL_PANEL, swr_bd, 0);
        draw_text_box(dst, 224, 4, 86, 27, swr_lbl, FONT_COMPACT, swr_fg, 1);

        char pwr_lbl[14];
        const unsigned dw = rs->tx_power_deciwatts;
        if (dw == 0u) {
            fxp_rt_strlcpy(pwr_lbl, "PWR --", sizeof(pwr_lbl));
        } else if (dw % 10u == 0u) {
            fxp_rt_snprintf(pwr_lbl, sizeof(pwr_lbl), "PWR %uW", dw / 10u);
        } else {
            fxp_rt_snprintf(pwr_lbl, sizeof(pwr_lbl), "PWR %u.%uW", dw / 10u, dw % 10u);
        }
        K->gfx.round_card(dst, 316, 4, 84, 27, 4, FXP_COL_PANEL, FXP_COL_PANEL, FXP_COL_BORDER, 0);
        draw_text_box(dst, 318, 4, 80, 18, pwr_lbl, FONT_COMPACT, dw ? FXP_COL_FOCUS : FXP_COL_MUTED, 1);
        K->gfx.fill_rect(dst, 322, 23, 72, 5, FXP_COL_PANEL_ALT);
        if (have_meter && po) {
            int bar_w = (int)((po * 72u + 254u) / 255u);
            if (bar_w > 72) bar_w = 72;
            K->gfx.fill_rect(dst, 322, 23, bar_w, 5, FXP_COL_AMBER);
        }
    } else {
        char blbl[20];
        ft8_app_band_label(rs->vfo_a_hz, blbl, sizeof(blbl));
        draw_label(dst, 241, 0, 157, FXP_TOPBAR_H, blbl, FXP_COL_MUTED);
    }

    for (int i = 0; i < MODE_COUNT; ++i)
        draw_btn(dst, 408 + 56 * i, 5, 52, 26, ft8_modes[i].name,
                 i == S->mode ? FXP_COL_ACCENT : FXP_COL_PANEL_ALT,
                 i == S->mode ? FXP_COL_BLACK : FXP_COL_TEXT, FXP_COL_BORDER, 0);

    char tx_status[16];
    const char *status = S->mode == MODE_JS8 ? "NORMAL" : "RX";
    uint16_t b_bg = FXP_COL_PANEL_ALT;
    uint16_t b_fg = FXP_COL_ACCENT;
    if (S->align_state == ALIGN_WAIT) {
        status = "ALIGN";
        b_bg = FXP_COL_AMBER;
        b_fg = FXP_COL_BLACK;
    } else if (is_tx) {
        fxp_rt_snprintf(tx_status, sizeof(tx_status), "TX %u", (unsigned)ft8_app_tx_offset_hz());
        status = tx_status;
        b_bg = FXP_COL_RED;
        b_fg = FXP_COL_TEXT;
    } else if (S->tx_phase == FT8_TX_ARMED) {
        status = S->full_enabled ? (S->auto_state == AUTO_CQ ? "AUTO CQ" : "AUTO ARM") : "ARM";
        b_bg = FXP_COL_AMBER;
        b_fg = FXP_COL_BLACK;
    } else if (S->mode == MODE_FT8) {
        uint8_t dp = ft8_dsp_deep_pass(S->dsp);
        if (dp != 0u) {
            static const char *const deep_lbl[5] = { "RX", "DEEP 1/3", "DEEP 2/3", "DEEP 3/3", "DEEP A7" };
            status = deep_lbl[dp <= 4u ? dp : 1u];
            b_bg = FXP_COL_AMBER;
            b_fg = FXP_COL_BLACK;
        } else if (S->full_enabled) {
            status = "FULL AUTO";
            b_bg = FXP_COL_GREEN;
            b_fg = FXP_COL_BLACK;
        } else if (S->deep_decode && !ft8_dsp_deep_available(S->dsp)) {
            status = "NO DEEP";
            b_bg = FXP_COL_RED;
            b_fg = FXP_COL_TEXT;
        } else if (S->deep_decode) {
            status = "RX DEEP";
        }
    } else if (S->full_enabled) {
        status = "FULL AUTO";
        b_bg = FXP_COL_GREEN;
        b_fg = FXP_COL_BLACK;
    }
    K->gfx.fill_rect(dst, 578, 6, 100, 24, b_bg);
    draw_text_box(dst, 578, 6, 100, 24, status, FONT_BODY, b_fg, 1);

    char clk[16];
    fxp_rt_snprintf(clk, sizeof(clk), "%02u:%02u:%02uZ", (unsigned)dt->hour, (unsigned)dt->min, (unsigned)dt->sec);
    draw_text_box(dst, 685, 0, 112, FXP_TOPBAR_H, clk, FONT_BODY, FXP_COL_TEXT, 1);
}

static void draw_softbar(struct fxp_surface *dst)
{
    K->gfx.fill_rect(dst, 0, FXP_SOFTBAR_Y, FXP_SCREEN_W, FXP_SOFTBAR_H, FXP_COL_TOPBAR);

    const char *lbl[6] = { "BACK", "", "", "", "", "HALT TX" };
    uint16_t bg[6] = { FXP_COL_PANEL_ALT, FXP_COL_PANEL_ALT, FXP_COL_PANEL_ALT,
                       FXP_COL_PANEL_ALT, FXP_COL_PANEL_ALT, FXP_COL_RED };
    uint16_t fg[6] = { FXP_COL_TEXT, FXP_COL_TEXT, FXP_COL_TEXT,
                       FXP_COL_TEXT, FXP_COL_TEXT, FXP_COL_TEXT };

    char align_lbl[16];
    if (S->align_state == ALIGN_WAIT) {
        int32_t rem = (S->align_last_rem_s >= 0) ? S->align_last_rem_s : (int32_t)(FT8_ALIGN_TIMEOUT_MS / 1000u);
        fxp_rt_snprintf(align_lbl, sizeof(align_lbl), "WAIT %ds", (int)rem);
    } else {
        fxp_rt_strlcpy(align_lbl, "AUTO ALIGN", sizeof(align_lbl));
    }

    if (S->cur_page == PAGE_OPERATE) {
        lbl[1] = "TX NEXT";
        bg[1] = (S->tx_phase != FT8_TX_IDLE) ? FXP_COL_ACCENT : FXP_COL_PANEL;
        fg[1] = (S->tx_phase != FT8_TX_IDLE) ? FXP_COL_BLACK : FXP_COL_TEXT;
        lbl[2] = "TX MSG";
        lbl[3] = "BAND/SYNC";
        lbl[4] = "SETUP";
    } else if (S->cur_page == PAGE_TX) {
        lbl[1] = "TX NEXT";
        bg[1] = (S->tx_phase != FT8_TX_IDLE) ? FXP_COL_ACCENT : FXP_COL_PANEL;
        fg[1] = (S->tx_phase != FT8_TX_IDLE) ? FXP_COL_BLACK : FXP_COL_TEXT;
        if (S->mode != MODE_JS8) {
            lbl[2] = "CALL CQ";
            lbl[3] = "EDIT DX";
        }
        lbl[4] = S->mode == MODE_JS8 ? "EDIT TEXT" : "EDIT FREE";
    } else if (S->cur_page == PAGE_BANDS) {
        lbl[1] = "SYNC DT";
        bg[1] = FXP_COL_ACCENT;
        fg[1] = FXP_COL_BLACK;
        lbl[2] = align_lbl;
        bg[2] = FXP_COL_AMBER;
        fg[2] = FXP_COL_BLACK;
        lbl[3] = "SET DATA-U";
        lbl[4] = "SAVE CFG";
    } else {
        lbl[1] = "SAVE CFG";
        bg[1] = FXP_COL_ACCENT;
        fg[1] = FXP_COL_BLACK;
        lbl[2] = "RELOAD LOG";
        lbl[3] = "RESET DEF";
        bg[3] = FXP_COL_RED;
        lbl[4] = "EDIT DX";
    }

    for (int i = 0; i < 6; ++i) {
        int bx = i * (FXP_SCREEN_W / 6) + 3;
        int bw = (FXP_SCREEN_W / 6) - 6;
        K->gfx.round_card(dst, bx, FXP_SOFTBAR_Y + 5, bw, FXP_SOFTBAR_H - 10, 4,
                          bg[i], bg[i], FXP_COL_BORDER, 0);
        draw_text_box(dst, bx + 3, FXP_SOFTBAR_Y + 5, bw - 6, FXP_SOFTBAR_H - 10,
                      lbl[i], FONT_BODY, fg[i], 1);
    }
}

static const char *slot_label(unsigned parity)
{
    if (S->mode == MODE_FT4)
        return parity ? "B" : "A";
    return parity ? "15/45" : "00/30";
}

static void draw_page_operate(struct fxp_surface *dst, const struct fxp_datetime *dt)
{
    const int oy = FXP_BODY_Y;

    /* Slot and transmit metadata beside the spectrum. */
    K->gfx.fill_rect(dst, 0, oy, FT8_LEFT_COL_W, FT8_ZONE_A_H, FXP_COL_PANEL);
    char tbuf[12];
    char *tp = fmt_u32_pad(tbuf, dt->hour, 2);
    *tp++ = ':';
    fmt_u32_pad(tp, dt->min, 2);
    draw_label(dst, 4, oy + 4, FT8_LEFT_COL_W - 8, 20, tbuf, FXP_COL_FOCUS);

    draw_label(dst, 4, oy + 26, FT8_LEFT_COL_W - 8, 20, slot_label(S->slot_parity), FXP_COL_TEXT);
    int pbar = S->slot_elapsed_ms * (FT8_LEFT_COL_W - 8u) / ft8_modes[S->mode].period_ms;
    K->gfx.fill_rect(dst, 4, oy + 50, FT8_LEFT_COL_W - 8, 6, FXP_COL_PANEL_ALT);
    K->gfx.fill_rect(dst, 4, oy + 50, pbar, 6, (S->tx_phase == FT8_TX_SENDING) ? FXP_COL_RED : FXP_COL_ACCENT);

    char fbuf[8];
    unsigned tx_hz = ft8_app_tx_offset_hz();
    fmt_u32_pad(fbuf, tx_hz, 1);
    draw_label(dst, 4, oy + 60, FT8_LEFT_COL_W - 8, 20, "TX", FXP_COL_RED);
    draw_label(dst, 4, oy + 82, FT8_LEFT_COL_W - 8, 20, fbuf, FXP_COL_RED);

    /* Spectrum overlay (lock-free read of smoothed spec_live) & waterfall (brief state_sem lock) */
    K->gfx.fill_rect(dst, FT8_WF_X, oy, FT8_WF_W, FT8_SPEC_H, FXP_COL_BG);

    float prev_x = (float)FT8_WF_X, prev_y = (float)(oy + FT8_SPEC_H - 2);
    for (int i = 0; i < FT8_WF_W; i += 2) {
        int b = (i * (FT8_NUM_BINS - 1)) / (FT8_WF_W - 1);
        float v = S->spec_live[b];
        if (!(v >= 0.0f && v <= 100.0f)) v = 0.0f;
        float py = (float)(oy + FT8_SPEC_H - 2) - (v * (float)(FT8_SPEC_H - 5)) * 0.01f;
        if (py < (float)(oy + 2)) py = (float)(oy + 2);
        float px = (float)(FT8_WF_X + i);
        if (i > 0)
            K->gfx.aa_line(dst, prev_x, prev_y, px, py, FXP_COL_ACCENT, 255u);
        prev_x = px;
        prev_y = py;
    }

    if (S->wf_vis) {
        if (S->state_sem > 0)
            K->rtos.sem_wait(S->state_sem, FXP_WAIT_FOREVER);
        uint16_t *px_base = (uint16_t *)dst->pixels;
        for (int r = 0; r < FT8_WF_H; ++r) {
            uint32_t ring_idx = (S->wf_vis_head + FT8_WF_VIS_ROWS - 1u - (uint32_t)r) % FT8_WF_VIS_ROWS;
            const uint8_t *src_row = S->wf_vis + ring_idx * FT8_WF_VIS_BINS;
            uint16_t *dst_row = px_base + (size_t)(oy + FT8_WF_Y + r) * dst->stride_px + FT8_WF_X;
            K->dsp.lut_blit_i8_to_565(src_row, dst_row, S->wf_lut, FT8_WF_VIS_BINS, FT8_WF_W);
        }
        if (S->state_sem > 0)
            K->rtos.sem_signal(S->state_sem);
    }

    /* RX / TX passband cursors */
    int rx_x = FT8_WF_X + (int)(((int32_t)S->rx_offset_hz - 200) * FT8_WF_W / 2800);
    int tx_x = FT8_WF_X + (int)(((int32_t)tx_hz - 200) * FT8_WF_W / 2800);
    if (rx_x >= FT8_WF_X && rx_x < FT8_CANVAS_W)
        K->gfx.line(dst, rx_x, oy, rx_x, oy + FT8_ZONE_A_H - 1, FXP_COL_FOCUS);
    if (tx_x >= FT8_WF_X && tx_x < FT8_CANVAS_W)
        K->gfx.line(dst, tx_x, oy, tx_x, oy + FT8_ZONE_A_H - 1, FXP_COL_RED);

    /* Zone B banner (y=144..165) */
    K->gfx.fill_rect(dst, 0, oy + FT8_ZONE_B_Y, FT8_CANVAS_W, FT8_ZONE_B_H, FXP_COL_PANEL_ALT);
    char bnr[80];
    if (S->cfg.view_mode == 0u) {
        fxp_rt_snprintf(bnr, sizeof(bnr), "SPLIT | %s%s:%u%s  %s%s:%u%s  %s%s",
                        S->focus_col == 0u ? "[" : "", slot_label(0), (unsigned)S->slot_last_count[0],
                        S->focus_col == 0u ? "]" : "",
                        S->focus_col == 1u ? "[" : "", slot_label(1), (unsigned)S->slot_last_count[1],
                        S->focus_col == 1u ? "]" : "",
                        S->dx_call[0] ? "DX:" : "", S->dx_call[0] ? S->dx_call : "");
    } else {
        fxp_rt_snprintf(bnr, sizeof(bnr), "WIDE  |  %s:%u  %s:%u  %s%s",
                        slot_label(0), (unsigned)S->slot_last_count[0],
                        slot_label(1), (unsigned)S->slot_last_count[1],
                        S->dx_call[0] ? "DX:" : "", S->dx_call[0] ? S->dx_call : "");
    }
    draw_label(dst, 8, oy + FT8_ZONE_B_Y, FT8_CANVAS_W - 16, FT8_ZONE_B_H, bnr, FXP_COL_FOCUS);

    /* Zone C decoded message panels (y=166..371) */
    if (S->cfg.view_mode == 0u) {
        int col_w = 396;
        int row_h = FT8_ZONE_C_H / FT8_SPLIT_ROWS;
        K->gfx.line(dst, 400, oy + FT8_ZONE_C_Y, 400, oy + FT8_CANVAS_H - 1, FXP_COL_BORDER);
        for (int col = 0; col < 2; ++col) {
            int bx = (col == 0) ? 2 : 402;
            int active_col = ((int)S->focus_col == col);
            if (active_col)
                K->gfx.fill_rect(dst, bx, oy + FT8_ZONE_C_Y - 2, col_w, 2, FXP_COL_FOCUS);
            int total = (int)S->slot_total[col];
            int start = (int)S->slot_scroll[col];
            if (start < 0) start = 0;
            int rw = (total > FT8_SPLIT_ROWS) ? (col_w - 5) : col_w;
            for (int i = 0; i < FT8_SPLIT_ROWS; ++i) {
                int idx = start + i;
                if (idx >= total)
                    break;
                draw_decode_row(dst, bx, oy + FT8_ZONE_C_Y + i * row_h, rw, row_h,
                                &S->slot_rows[col][idx], (S->focus_row == (col * FT8_MAX_RESULTS + idx)));
            }
            draw_scrollbar(dst, bx + col_w - 3, oy + FT8_ZONE_C_Y + 1,
                           FT8_SPLIT_ROWS * row_h - 2, total, FT8_SPLIT_ROWS, start, active_col);
        }
    } else {
        int row_h = FT8_ZONE_C_H / FT8_WIDE_ROWS;
        int total = (int)S->wide_count;
        int start = (int)S->wide_scroll;
        if (start < 0) start = 0;
        int rw = (total > FT8_WIDE_ROWS) ? (FT8_CANVAS_W - 13) : (FT8_CANVAS_W - 8);
        for (int i = 0; i < FT8_WIDE_ROWS; ++i) {
            int idx = start + i;
            if (idx >= total)
                break;
            draw_decode_row(dst, 4, oy + FT8_ZONE_C_Y + i * row_h, rw, row_h,
                            &S->wide_rows[idx], (S->focus_row == idx));
        }
        draw_scrollbar(dst, FT8_CANVAS_W - 7, oy + FT8_ZONE_C_Y + 1,
                       FT8_WIDE_ROWS * row_h - 2, total, FT8_WIDE_ROWS, start, 1);
    }

    /* Bottom status + 3 quick buttons strip (y=374..428); PAGE > removed (SUB dial scrolls). */
    int by = 374, bh = 54;
    K->gfx.round_card(dst, 4, by, 432, bh, 4, FXP_COL_PANEL, FXP_COL_PANEL,
                      S->full_enabled ? FXP_COL_GREEN : FXP_COL_BORDER, S->full_enabled);
    char l1[64], l2[64];
    const char *st_pfx = (S->tx_phase == FT8_TX_SENDING) ? "TX: "
                       : (S->tx_phase == FT8_TX_ARMED ? "ARM: " : (S->full_enabled ? "AUTO: " : "RX: "));
    fxp_rt_snprintf(l1, sizeof(l1), "%s%s", st_pfx, S->tx_text[0] ? S->tx_text : S->cfg.my_call);
    if (S->full_enabled) {
        fxp_rt_snprintf(l2, sizeof(l2), "DX:%s Q:%u D:%u | TX:%u",
                        S->dx_call[0] ? S->dx_call : "---",
                        (unsigned)S->full_count, (unsigned)S->full_done, tx_hz);
    } else {
        fxp_rt_snprintf(l2, sizeof(l2), "DX:%s | RX:%u TX:%u",
                        S->dx_call[0] ? S->dx_call : "---",
                        (unsigned)S->rx_offset_hz, tx_hz);
    }
    draw_label(dst, 10, by + 5, 420, 22, l1, FXP_COL_FOCUS);
    draw_label(dst, 10, by + 28, 420, 22, l2, FXP_COL_TEXT);

    draw_btn(dst, 442, by, 114, bh, slot_label(S->cfg.tx_slot),
             FXP_COL_PANEL_ALT, FXP_COL_ACCENT, FXP_COL_BORDER, 0);
    draw_btn(dst, 562, by, 114, bh, S->cfg.tx_hold ? "TX LOCK" : "TX HOLD",
             FXP_COL_PANEL_ALT, FXP_COL_TEXT, FXP_COL_BORDER, S->cfg.tx_hold);
    static const char *const sort_lbl[3] = { "RARE", "SORT dB", "SORT km" };
    draw_btn(dst, 682, by, 114, bh, sort_lbl[S->cfg.sort_mode % 3u],
             FXP_COL_PANEL_ALT, FXP_COL_TEXT, FXP_COL_BORDER, 0);
}

static void draw_page_tx(struct fxp_surface *dst, const struct fxp_radio_state *rs)
{
    K->gfx.round_card(dst, 12, 44, 452, 380, 6, FXP_COL_PANEL, FXP_COL_PANEL, FXP_COL_BORDER, 0);
    draw_label(dst, 24, 49, 428, 24, "TX MESSAGES", FXP_COL_ACCENT);

    if (S->mode == MODE_JS8) {
        draw_btn(dst, 22, 78, 432, 50, S->js8_text[0] ? S->js8_text : "ENTER JS8 TEXT",
                 FXP_COL_PANEL_ALT, FXP_COL_TEXT, FXP_COL_BORDER, 0);
        char hz_buf[20];
        fxp_rt_snprintf(hz_buf, sizeof(hz_buf), "%u Hz", (unsigned)S->cfg.tx_offset_hz);
        draw_stepper(dst, 22, 352, 432, 62, "TX AUDIO FREQ", hz_buf);
        return;
    }

    for (unsigned i = 0u; i < FT8_TX_MESSAGES; ++i) {
        char msg[FT8_MESSAGE_CHARS], row[52];
        ft8_app_build_std_msg(i, msg, sizeof(msg));
        if (i == FT8_TX_FREE)      fxp_rt_snprintf(row, sizeof(row), "FREE: %s", msg);
        else if (i == FT8_TX_CQ)   fxp_rt_snprintf(row, sizeof(row), "Tx6 : %s", msg);
        else                       fxp_rt_snprintf(row, sizeof(row), "Tx%u : %s", i + 1u, msg);
        int ry = 78 + (int)i * 38;
        int sel = (S->tx_selection == i);
        draw_btn(dst, 22, ry, 432, 34, row,
                 sel ? FXP_RGB565(28, 52, 80) : FXP_COL_PANEL_ALT,
                 sel ? FXP_COL_FOCUS : FXP_COL_TEXT, FXP_COL_BORDER, sel);
    }

    char hz_buf[20];
    fxp_rt_snprintf(hz_buf, sizeof(hz_buf), "%u Hz", (unsigned)S->cfg.tx_offset_hz);
    draw_stepper(dst, 22, 352, 432, 62, "TX AUDIO FREQ", hz_buf);

    K->gfx.round_card(dst, 476, 44, 312, 380, 6, FXP_COL_PANEL, FXP_COL_PANEL, FXP_COL_BORDER, 0);
    draw_label(dst, 488, 49, 288, 24, "AUTO QSO & FULL AUTO", FXP_COL_ACCENT);

    draw_btn(dst, 486, 78, 292, 42, S->cfg.auto_qso ? "AUTO QSO: ON" : "AUTO QSO: OFF",
             S->cfg.auto_qso ? FXP_COL_GREEN : FXP_COL_PANEL_ALT,
             S->cfg.auto_qso ? FXP_COL_BLACK : FXP_COL_TEXT, FXP_COL_BORDER, 0);
    draw_btn(dst, 486, 128, 292, 42, S->full_enabled ? "STOP FULL AUTO" : "START FULL AUTO",
             FXP_COL_AMBER, FXP_COL_BLACK, FXP_COL_BORDER, S->full_enabled);

    char m1[16], m2[16], m3[16];
    fxp_rt_snprintf(m1, sizeof(m1), "QSO:%u", (unsigned)S->full_done);
    if (!S->cfg.full_auto_cq)
        fxp_rt_strlcpy(m2, "CQ:OFF", sizeof(m2));
    else if (S->cfg.cq_rounds <= 0)
        fxp_rt_strlcpy(m2, "CQ:INF", sizeof(m2));
    else
        fxp_rt_snprintf(m2, sizeof(m2), "CQ:%d", (int)S->cfg.cq_rounds);
    fxp_rt_snprintf(m3, sizeof(m3), "%u.%uW", (unsigned)(rs->tx_power_deciwatts / 10u),
                    (unsigned)(rs->tx_power_deciwatts % 10u));
    draw_btn(dst, 486, 178, 92, 52, m1, FXP_COL_PANEL_ALT, FXP_COL_GREEN, FXP_COL_BORDER, 0);
    draw_btn(dst, 584, 178, 96, 52, m2, FXP_COL_PANEL_ALT, FXP_COL_FOCUS, FXP_COL_BORDER, 0);
    draw_btn(dst, 686, 178, 92, 52, m3, FXP_COL_PANEL_ALT, FXP_COL_ACCENT, FXP_COL_BORDER, 0);

    K->gfx.round_card(dst, 486, 238, 292, 174, 4, FXP_COL_PANEL_ALT, FXP_COL_PANEL_ALT, FXP_COL_BORDER, 0);
    char qhdr[32];
    fxp_rt_snprintf(qhdr, sizeof(qhdr), "QUEUE (%u) %s", (unsigned)S->full_count,
                    S->cfg.full_target_mode ? "GRID" : "CALL");
    draw_label(dst, 496, 242, 272, 24, qhdr, FXP_COL_MUTED);
    for (int i = 0; i < (int)S->full_count && i < 5; ++i) {
        const struct ft8_full_peer *p = &S->full_queue[i];
        const char *tag = p->calling_me ? "ME" : (p->is_rr73 ? "RR" : "CQ");
        char qline[36];
        fxp_rt_snprintf(qline, sizeof(qline), "%s %s %s %+d",
                        p->call, p->grid[0] ? p->grid : "----", tag, (int)p->db);
        uint16_t col = p->calling_me ? FXP_COL_RED : (p->is_new_grid ? FXP_COL_GREEN : FXP_COL_TEXT);
        draw_text_box(dst, 496, 268 + i * 26, 272, 24, qline, FONT_COMPACT, col, 0);
    }
}

static void draw_page_bands(struct fxp_surface *dst, const struct fxp_radio_state *rs)
{
    K->gfx.round_card(dst, 12, 44, 384, 380, 6, FXP_COL_PANEL, FXP_COL_PANEL, FXP_COL_BORDER, 0);
    draw_label(dst, 24, 49, 360, 24, "WORKING FREQUENCIES", FXP_COL_ACCENT);

    for (unsigned i = 0u; i < 10u; ++i) {
        uint64_t bhz = 0ull;
        const char *blbl = "";
        ft8_app_get_band_def(i, &bhz, &blbl);
        if (!bhz)
            continue;
        int col = (int)(i & 1u);
        int row = (int)(i >> 1);
        int bx = 24 + col * 186;
        int by = 78 + row * 68;
        int cur = (rs->vfo_a_hz >= bhz - 5000ull && rs->vfo_a_hz <= bhz + 5000ull);
        draw_btn(dst, bx, by, 174, 58, blbl,
                 cur ? FXP_COL_ACCENT : FXP_COL_PANEL_ALT,
                 cur ? FXP_COL_BLACK : FXP_COL_TEXT, FXP_COL_BORDER, cur);
    }

    K->gfx.round_card(dst, 408, 44, 380, 380, 6, FXP_COL_PANEL, FXP_COL_PANEL, FXP_COL_BORDER, 0);
    draw_label(dst, 420, 49, 356, 24, "CLOCK & SLOT SYNC", FXP_COL_ACCENT);

    char offb[20], dtb[20];
    if (S->align_state == ALIGN_WAIT) {
        int32_t rem = (S->align_last_rem_s >= 0) ? S->align_last_rem_s : (int32_t)(FT8_ALIGN_TIMEOUT_MS / 1000u);
        fxp_rt_snprintf(offb, sizeof(offb), "WAIT %ds", (int)rem);
    } else {
        fxp_rt_snprintf(offb, sizeof(offb), "OFF:%d ms", (int)S->cfg.time_offset_ms);
    }
    fxp_rt_snprintf(dtb, sizeof(dtb), "DT:%d ms", S->has_avg_dt ? (int)S->avg_dt_ms : 0);

    draw_btn(dst, 420, 76, 172, 56, offb, FXP_COL_PANEL_ALT, FXP_COL_FOCUS, FXP_COL_BORDER, 0);
    draw_btn(dst, 604, 76, 172, 56, dtb,  FXP_COL_PANEL_ALT, FXP_COL_ACCENT, FXP_COL_BORDER, 0);

    draw_btn(dst, 420, 142, 172, 42, "APPLY AVG DT", FXP_COL_ACCENT, FXP_COL_BLACK, FXP_COL_BORDER, 0);
    draw_btn(dst, 604, 142, 172, 42,
             (S->align_state == ALIGN_WAIT) ? offb : "AUTO ALIGN 30s",
             FXP_COL_AMBER, FXP_COL_BLACK, FXP_COL_BORDER, (S->align_state == ALIGN_WAIT));

    char fstr[20], tzstr[20];
    fxp_rt_snprintf(fstr, sizeof(fstr), "%d ms", (int)S->cfg.time_offset_ms);
    fxp_rt_snprintf(tzstr, sizeof(tzstr), "%d min", (int)S->cfg.utc_tz_min);
    draw_stepper(dst, 420, 194, 356, 56, "FINE OFFSET (+/-100 ms)", fstr);
    draw_stepper(dst, 420, 260, 356, 56, "UTC TIMEZONE (+/-30 min)", tzstr);
    draw_btn(dst, 420, 328, 356, 44, "RESET OFFSET TO 0.00s",
             FXP_COL_PANEL_ALT, FXP_COL_MUTED, FXP_COL_BORDER, 0);
    if (S->mode == MODE_FT8 && S->dec_task >= 0) {
        if (ft8_dsp_deep_available(S->dsp))
            draw_btn(dst, 420, 378, 356, 36, S->deep_decode ? "DEEP ON" : "DEEP OFF",
                     S->deep_decode ? FXP_COL_ACCENT : FXP_COL_PANEL_ALT,
                     S->deep_decode ? FXP_COL_BLACK : FXP_COL_TEXT, FXP_COL_BORDER, S->deep_decode);
        else
            draw_btn(dst, 420, 378, 356, 36, "DEEP: NO RAM",
                     FXP_COL_RED, FXP_COL_TEXT, FXP_COL_BORDER, 0);
    }
}

static void draw_page_setup(struct fxp_surface *dst)
{
    K->gfx.round_card(dst, 12, 44, 384, 380, 6, FXP_COL_PANEL, FXP_COL_PANEL, FXP_COL_BORDER, 0);
    draw_label(dst, 24, 49, 360, 24, "STATION & AUTOMATION", FXP_COL_ACCENT);

    char b1[24], b2[24], b3[24], b4[24];
    fxp_rt_snprintf(b1, sizeof(b1), "CALL %s", S->cfg.my_call);
    fxp_rt_snprintf(b2, sizeof(b2), "GRID: %s", S->cfg.my_grid);
    draw_btn(dst, 24, 76, 174, 46, b1, FXP_COL_PANEL_ALT, FXP_COL_FOCUS, FXP_COL_BORDER, 0);
    draw_btn(dst, 210, 76, 174, 46, b2, FXP_COL_PANEL_ALT, FXP_COL_FOCUS, FXP_COL_BORDER, 0);

    fxp_rt_snprintf(b3, sizeof(b3), "%u", (unsigned)S->cfg.retries);
    if (S->cfg.cq_rounds <= 0)
        fxp_rt_strlcpy(b4, "INF", sizeof(b4));
    else
        fxp_rt_snprintf(b4, sizeof(b4), "%d", (int)S->cfg.cq_rounds);
    draw_stepper(dst, 24,  128, 174, 54, "QSO RETRIES", b3);
    draw_stepper(dst, 210, 128, 174, 54, "CQ ROUNDS",   b4);

    draw_btn(dst, 24, 188, 174, 42,
             S->cfg.full_target_mode ? "ONLY NEW GRID" : "ONLY NEW CALL",
             S->cfg.full_target_mode ? FXP_COL_GREEN : FXP_COL_ACCENT,
             FXP_COL_BLACK, FXP_COL_BORDER, 0);
    draw_btn(dst, 210, 188, 174, 42,
             S->cfg.full_chase_rr73 ? "CHASE RR73:ON" : "CHASE RR73:OFF",
             S->cfg.full_chase_rr73 ? FXP_COL_GREEN : FXP_COL_PANEL_ALT,
             S->cfg.full_chase_rr73 ? FXP_COL_BLACK : FXP_COL_TEXT, FXP_COL_BORDER, 0);

    draw_btn(dst, 24, 236, 174, 42,
             S->cfg.full_auto_cq ? "AUTO CQ: ON" : "AUTO CQ: OFF",
             S->cfg.full_auto_cq ? FXP_COL_GREEN : FXP_COL_PANEL_ALT,
             S->cfg.full_auto_cq ? FXP_COL_BLACK : FXP_COL_TEXT, FXP_COL_BORDER, 0);
    draw_btn(dst, 210, 236, 174, 42,
             S->cfg.end_with_rr73 ? "END: RR73" : "END: RRR",
             S->cfg.end_with_rr73 ? FXP_COL_GREEN : FXP_COL_PANEL_ALT,
             S->cfg.end_with_rr73 ? FXP_COL_BLACK : FXP_COL_TEXT, FXP_COL_BORDER, 0);

    draw_btn(dst, 24, 284, 360, 42,
             S->cfg.tap_mode == 0u ? "ROW TAP: 1-TAP AUTO" : "ROW TAP: SELECT ONLY",
             FXP_COL_PANEL_ALT, FXP_COL_TEXT, FXP_COL_BORDER, 0);
    draw_btn(dst, 24, 332, 360, 42,
             S->cfg.view_mode == 0u ? "VIEW: SPLIT BY SLOT" : "VIEW: WIDE STREAM",
             FXP_COL_PANEL_ALT, FXP_COL_TEXT, FXP_COL_BORDER, 0);
    draw_text_box(dst, 24, 382, 360, 32, "SETTINGS AUTO-SAVE TO SD | TX FREQ LOCKED",
                  FONT_COMPACT, FXP_COL_MUTED, 1);

    K->gfx.round_card(dst, 408, 44, 380, 380, 6, FXP_COL_PANEL, FXP_COL_PANEL, FXP_COL_BORDER, 0);
    draw_label(dst, 420, 48, 268, 24, "ADIF LOGBOOK", FXP_COL_ACCENT);
    K->gfx.round_card(dst, 694, 48, 84, 24, 4,
                      S->log_band_filter ? FXP_COL_ACCENT : FXP_COL_PANEL_ALT,
                      S->log_band_filter ? FXP_COL_ACCENT : FXP_COL_PANEL_ALT,
                      FXP_COL_BORDER, 0);
    draw_text_box(dst, 694, 48, 84, 24, ft8_log_band_name(S->log_band_filter),
                  FONT_COMPACT, S->log_band_filter ? FXP_COL_BLACK : FXP_COL_FOCUS, 1);

    unsigned fcount = ft8_log_filtered_count(S->log_band_filter);
    if (fcount > 0u) {
        if (S->log_sel < 0) S->log_sel = 0;
        if (S->log_sel >= (int)fcount) S->log_sel = (int16_t)(fcount - 1u);
    } else {
        S->log_sel = 0;
        S->log_scroll = 0;
    }
    char lstat[44];
    if (fcount > 0u) {
        fxp_rt_snprintf(lstat, sizeof(lstat), "%u QSOs | %u GRIDS (%u/%u)",
                        (unsigned)S->total_logged, (unsigned)S->worked_grid_count,
                        (unsigned)S->log_sel + 1u, fcount);
    } else {
        fxp_rt_snprintf(lstat, sizeof(lstat), "%u QSOs | %u GRIDS",
                        (unsigned)S->total_logged, (unsigned)S->worked_grid_count);
    }
    draw_text_box(dst, 420, 74, 358, 20, lstat, FONT_COMPACT, FXP_COL_AMBER, 0);

    int rw = (fcount > FT8_LOG_VIS_ROWS) ? 356 : 362;
    for (int i = 0; i < FT8_LOG_VIS_ROWS; ++i) {
        unsigned idx = (unsigned)(S->log_scroll + i);
        if (idx >= fcount)
            break;
        const struct ft8_log_entry *q = ft8_log_filtered_get(S->log_band_filter, idx);
        if (!q)
            break;
        int ry = 98 + i * 31;
        int sel = ((int)idx == (int)S->log_sel);
        uint16_t bg = sel ? FXP_RGB565(28, 52, 86) : FXP_COL_PANEL_ALT;
        K->gfx.round_card(dst, 418, ry, rw, 29, 3, bg, bg, sel ? FXP_COL_FOCUS : FXP_COL_BORDER, sel);

        char dt_s[14];
        if (fxp_rt_strlen(q->date) >= 8u && fxp_rt_strlen(q->time) >= 4u) {
            dt_s[0] = q->date[4]; dt_s[1] = q->date[5]; dt_s[2] = '-';
            dt_s[3] = q->date[6]; dt_s[4] = q->date[7]; dt_s[5] = ' ';
            dt_s[6] = q->time[0]; dt_s[7] = q->time[1]; dt_s[8] = ':';
            dt_s[9] = q->time[2]; dt_s[10] = q->time[3]; dt_s[11] = '\0';
        } else {
            fxp_rt_strlcpy(dt_s, "--/-- --:--", sizeof(dt_s));
        }
        char row[48];
        fxp_rt_snprintf(row, sizeof(row), "%s %-8s %-4s %-2s %s",
                        dt_s, q->call, q->grid[0] ? q->grid : "----",
                        q->cc[0] ? q->cc : "--", ft8_log_band_name(q->band_id));
        draw_text_box(dst, 424, ry, rw - 12, 29, row, FONT_COMPACT,
                      sel ? FXP_COL_FOCUS : FXP_COL_TEXT, 0);
    }
    draw_scrollbar(dst, 779, 99, FT8_LOG_VIS_ROWS * 31 - 3, (int)fcount,
                   FT8_LOG_VIS_ROWS, (int)S->log_scroll, 1);

    draw_btn(dst, 418, 384, 96, 32, "< PREV", FXP_COL_PANEL_ALT, FXP_COL_TEXT, FXP_COL_BORDER, 0);
    draw_btn(dst, 520, 384, 156, 32, "QSO DETAIL",
             fcount ? FXP_COL_ACCENT : FXP_COL_PANEL_ALT,
             fcount ? FXP_COL_BLACK : FXP_COL_MUTED, FXP_COL_BORDER, 0);
    draw_btn(dst, 682, 384, 96, 32, "NEXT >", FXP_COL_PANEL_ALT, FXP_COL_TEXT, FXP_COL_BORDER, 0);
}

static void draw_log_detail(struct fxp_surface *dst)
{
    unsigned fcount = ft8_log_filtered_count(S->log_band_filter);
    if (fcount == 0u) {
        S->log_detail_open = 0u;
        return;
    }
    if (S->log_sel < 0) S->log_sel = 0;
    if (S->log_sel >= (int)fcount) S->log_sel = (int16_t)(fcount - 1u);
    const struct ft8_log_entry *q = ft8_log_filtered_get(S->log_band_filter, (unsigned)S->log_sel);
    if (!q) {
        S->log_detail_open = 0u;
        return;
    }

    K->gfx.blend_rect(dst, 0, FXP_BODY_Y, FXP_SCREEN_W, FXP_BODY_H, FXP_COL_BLACK, 185u);
    K->gfx.round_card(dst, 70, 72, 660, 324, 8, FXP_COL_PANEL, FXP_COL_PANEL, FXP_COL_FOCUS, 1);

    char hdr[48];
    fxp_rt_snprintf(hdr, sizeof(hdr), "QSO DETAIL  (#%u / %u)  [%s]",
                    (unsigned)S->log_sel + 1u, fcount, ft8_log_band_name(S->log_band_filter));
    draw_label(dst, 88, 82, 624, 24, hdr, FXP_COL_ACCENT);

    char title[48];
    fxp_rt_snprintf(title, sizeof(title), "%s (%s)  |  %s  %s",
                    q->call, q->cc[0] ? q->cc : "--",
                    q->mode[0] ? q->mode : "FT8", ft8_log_band_name(q->band_id));
    K->gfx.round_card(dst, 86, 112, 628, 42, 4, FXP_COL_PANEL_ALT, FXP_COL_PANEL_ALT, FXP_COL_BORDER, 0);
    draw_text_box(dst, 96, 112, 608, 42, title, FONT_LARGE, FXP_COL_FOCUS, 0);

    char l1[52], l2[52], l3[52], l4[52];
    if (fxp_rt_strlen(q->date) >= 8u && fxp_rt_strlen(q->time) >= 6u) {
        fxp_rt_snprintf(l1, sizeof(l1), "UTC TIME  : %c%c%c%c-%c%c-%c%c  %c%c:%c%c:%c%cZ",
                        q->date[0], q->date[1], q->date[2], q->date[3],
                        q->date[4], q->date[5], q->date[6], q->date[7],
                        q->time[0], q->time[1], q->time[2], q->time[3], q->time[4], q->time[5]);
    } else {
        fxp_rt_strlcpy(l1, "UTC TIME  : --", sizeof(l1));
    }
    uint32_t mhz = (uint32_t)(q->freq_hz / 1000000ull);
    uint32_t khz = (uint32_t)((q->freq_hz / 1000ull) % 1000ull);
    uint32_t hz  = (uint32_t)(q->freq_hz % 1000ull);
    fxp_rt_snprintf(l2, sizeof(l2), "FREQUENCY : %u.%03u.%03u MHz",
                    (unsigned)mhz, (unsigned)khz, (unsigned)hz);
    if (q->grid[0] && q->km != FT8_DISTANCE_UNKNOWN)
        fxp_rt_snprintf(l3, sizeof(l3), "GRID / KM : %s  (%u km)", q->grid, (unsigned)q->km);
    else if (q->grid[0])
        fxp_rt_snprintf(l3, sizeof(l3), "GRID / KM : %s", q->grid);
    else
        fxp_rt_strlcpy(l3, "GRID / KM : ----", sizeof(l3));
    fxp_rt_snprintf(l4, sizeof(l4), "RST S / R : %s  /  %s",
                    q->rst_s[0] ? q->rst_s : "--", q->rst_r[0] ? q->rst_r : "--");

    draw_label(dst, 96, 166, 608, 28, l1, FXP_COL_TEXT);
    draw_label(dst, 96, 200, 608, 28, l2, FXP_COL_TEXT);
    draw_label(dst, 96, 234, 608, 28, l3, FXP_COL_GREEN);
    draw_label(dst, 96, 268, 608, 28, l4, FXP_COL_TEXT);

    draw_btn(dst, 86,  340, 138, 40, "< PREV", FXP_COL_PANEL_ALT, FXP_COL_TEXT,  FXP_COL_BORDER, 0);
    draw_btn(dst, 236, 340, 138, 40, "NEXT >", FXP_COL_PANEL_ALT, FXP_COL_TEXT,  FXP_COL_BORDER, 0);
    draw_btn(dst, 386, 340, 156, 40, "SET DX", FXP_COL_GREEN,     FXP_COL_BLACK, FXP_COL_BORDER, 0);
    draw_btn(dst, 554, 340, 160, 40, "CLOSE",  FXP_COL_PANEL_ALT, FXP_COL_TEXT,  FXP_COL_BORDER, 0);
}

static const char *const KB_ROWS[4] = {
    "1234567890",
    "QWERTYUIOP",
    "ASDFGHJKL/",
    "ZXCVBNM -+"
};

static void draw_keyboard_modal(struct fxp_surface *dst)
{
    K->gfx.blend_rect(dst, 0, FXP_BODY_Y, FXP_SCREEN_W, FXP_BODY_H, FXP_COL_BLACK, 180u);
    K->gfx.round_card(dst, 40, 130, 720, 296, 8, FXP_COL_PANEL, FXP_COL_PANEL, FXP_COL_FOCUS, 1);

    draw_label(dst, 56, 134, 688, 26, S->kb_title, FXP_COL_ACCENT);
    K->gfx.round_card(dst, 56, 162, 688, 36, 4, FXP_COL_BLACK, FXP_COL_BLACK, FXP_COL_BORDER, 0);
    char disp[JS8_TEXT_CHARS + 1];
    fxp_rt_snprintf(disp, sizeof(disp), "%s_", S->kb_buf);
    draw_text_box(dst, 66, 162, 668, 36, disp, FONT_LARGE, FXP_COL_FOCUS, 0);

    for (int r = 0; r < 4; ++r) {
        int ky = 206 + r * 44;
        for (int c = 0; c < 10; ++c) {
            char ch_s[2] = { KB_ROWS[r][c], '\0' };
            int kx = 56 + c * 69;
            K->gfx.round_card(dst, kx, ky, 64, 38, 4, FXP_COL_PANEL_ALT, FXP_COL_PANEL_ALT, FXP_COL_BORDER, 0);
            draw_text_box(dst, kx, ky, 64, 38, ch_s, FONT_LARGE, FXP_COL_TEXT, 1);
        }
    }

    int ay = 382;
    draw_btn(dst, 56,  ay, 130, 36, "SPACE",  FXP_COL_PANEL_ALT, FXP_COL_TEXT,  FXP_COL_BORDER, 0);
    draw_btn(dst, 194, ay, 130, 36, "BKSP",   FXP_COL_PANEL_ALT, FXP_COL_AMBER, FXP_COL_BORDER, 0);
    draw_btn(dst, 332, ay, 130, 36, "CLEAR",  FXP_COL_PANEL_ALT, FXP_COL_RED,   FXP_COL_BORDER, 0);
    draw_btn(dst, 470, ay, 130, 36, "CANCEL", FXP_COL_RED,       FXP_COL_TEXT,  FXP_COL_BORDER, 0);
    draw_btn(dst, 608, ay, 136, 36, "OK",     FXP_COL_GREEN,     FXP_COL_BLACK, FXP_COL_BORDER, 0);
}

void ft8_ui_open_kb(uint8_t target, const char *title, const char *init_text, uint8_t max_len)
{
    if (!S)
        return;
    S->kb_target = target;
    S->kb_max_len = (max_len >= sizeof(S->kb_buf)) ? sizeof(S->kb_buf) - 1u : max_len;
    fxp_rt_strlcpy(S->kb_title, title ? title : "INPUT", sizeof(S->kb_title));
    fxp_rt_strlcpy(S->kb_buf, init_text ? init_text : "", sizeof(S->kb_buf));
    S->ui_dirty = 1u;
}

static void kb_commit(void)
{
    if (S->kb_target == KB_MY_CALL) {
        fxp_rt_strlcpy(S->cfg.my_call, S->kb_buf, sizeof(S->cfg.my_call));
        ft8_app_save_cfg(0);
        ft8_app_refresh_row_flags();
    } else if (S->kb_target == KB_MY_GRID) {
        fxp_rt_strlcpy(S->cfg.my_grid, S->kb_buf, sizeof(S->cfg.my_grid));
        ft8_app_save_cfg(0);
        ft8_app_refresh_row_flags();
    } else if (S->kb_target == KB_DX_CALL) {
        fxp_rt_strlcpy(S->dx_call, S->kb_buf, sizeof(S->dx_call));
    } else if (S->kb_target == KB_FREE_TEXT) {
        if (S->mode == MODE_JS8)
            fxp_rt_strlcpy(S->js8_text, S->kb_buf, sizeof(S->js8_text));
        else
            fxp_rt_strlcpy(S->cfg.free_text, S->kb_buf, sizeof(S->cfg.free_text));
    }
    S->kb_target = KB_NONE;
    S->ui_dirty = 1u;
}

static void draw_js8_detail(struct fxp_surface *dst)
{
    K->gfx.blend_rect(dst, 0, FXP_BODY_Y, FXP_SCREEN_W, FXP_BODY_H, FXP_COL_BLACK, 180u);
    K->gfx.round_card(dst, 40, 138, 720, 174, 8, FXP_COL_PANEL, FXP_COL_PANEL, FXP_COL_FOCUS, 1);
    const char *text = S->js8_detail;
    for (int y = 150; *text; y += 31) {
        /* 43 large-font cells fit on one line. At most three lines are needed. */
        char line[44];
        fxp_rt_strlcpy(line, text, sizeof(line));
        draw_text_box(dst, 56, y, 688, 30, line, FONT_LARGE, FXP_COL_TEXT, 0);
        text += fxp_rt_strlen(line);
    }
    draw_btn(dst, 610, 258, 134, 38, "CLOSE", FXP_COL_PANEL_ALT, FXP_COL_TEXT, FXP_COL_BORDER, 0);
}

void ft8_ui_draw_frame(struct ft8_app *app)
{
    if (!app || !app->k)
        return;

    struct fxp_fb_buf fb;
    if (app->k->gfx.acquire_back(&fb, 1) != 0)
        return;

    struct fxp_surface *dst = &fb.surf;
    app->k->gfx.fill_rect(dst, 0, 0, FXP_SCREEN_W, FXP_SCREEN_H, FXP_COL_BG);

    struct fxp_radio_state rs;
    struct fxp_datetime dt;
    app->k->radio.get_state(&rs);
    ft8_app_get_utc_adjusted(&dt, app->cfg.utc_tz_min);

    draw_topbar(dst, &rs, &dt);

    if (app->cur_page == PAGE_OPERATE)
        draw_page_operate(dst, &dt);
    else if (app->cur_page == PAGE_TX)
        draw_page_tx(dst, &rs);
    else if (app->cur_page == PAGE_BANDS)
        draw_page_bands(dst, &rs);
    else
        draw_page_setup(dst);

    draw_softbar(dst);

    if (app->kb_target != KB_NONE)
        draw_keyboard_modal(dst);
    else if (app->log_detail_open)
        draw_log_detail(dst);
    else if (app->js8_detail[0])
        draw_js8_detail(dst);

    uint32_t now = app->k->time.now_ms();
    if (app->toast_msg[0] && (int32_t)(app->toast_until_ms - now) > 0) {
        app->k->gfx.round_card(dst, 100, 382, 600, 38, 6, FXP_COL_TOPBAR, FXP_COL_TOPBAR, FXP_COL_FOCUS, 1);
        draw_text_box(dst, 112, 382, 576, 38, app->toast_msg, FONT_BODY, FXP_COL_FOCUS, 1);
    }

    app->k->gfx.present();
}

static void handle_kb_touch(int x, int y)
{
    for (int r = 0; r < 4; ++r) {
        int ky = 206 + r * 44;
        for (int c = 0; c < 10; ++c) {
            int kx = 56 + c * 69;
            if (in_rect(x, y, kx, ky, 64, 38)) {
                size_t l = fxp_rt_strlen(S->kb_buf);
                if (l < S->kb_max_len) {
                    S->kb_buf[l] = KB_ROWS[r][c];
                    S->kb_buf[l + 1u] = '\0';
                }
                K->input.beep(1u);
                S->ui_dirty = 1u;
                return;
            }
        }
    }
    int ay = 382;
    if (in_rect(x, y, 56, ay, 130, 36)) {
        size_t l = fxp_rt_strlen(S->kb_buf);
        if (l < S->kb_max_len) { S->kb_buf[l] = ' '; S->kb_buf[l + 1u] = '\0'; }
        K->input.beep(1u);
    } else if (in_rect(x, y, 194, ay, 130, 36)) {
        size_t l = fxp_rt_strlen(S->kb_buf);
        if (l > 0u) S->kb_buf[l - 1u] = '\0';
        K->input.beep(1u);
    } else if (in_rect(x, y, 332, ay, 130, 36)) {
        S->kb_buf[0] = '\0';
        K->input.beep(1u);
    } else if (in_rect(x, y, 470, ay, 130, 36)) {
        S->kb_target = KB_NONE;
        K->input.beep(1u);
    } else if (in_rect(x, y, 608, ay, 136, 36)) {
        kb_commit();
        K->input.beep(2u);
    }
    S->ui_dirty = 1u;
}

static void handle_softbar_touch(int slot)
{
    K->input.beep(1u);
    if (slot == 0) {
        if (S->cur_page != PAGE_OPERATE)
            S->cur_page = PAGE_OPERATE;
        else if (S->tx_phase != FT8_TX_IDLE)
            ft8_app_halt_tx();
        else
            S->running = 0u;
    } else if (slot == 5) {
        ft8_app_halt_tx();
    } else if (S->cur_page == PAGE_OPERATE) {
        if (slot == 1)      ft8_app_arm_tx(S->tx_selection);
        else if (slot == 2) S->cur_page = PAGE_TX;
        else if (slot == 3) S->cur_page = PAGE_BANDS;
        else if (slot == 4) S->cur_page = PAGE_SETUP;
    } else if (S->cur_page == PAGE_TX) {
        if (slot == 1)      ft8_app_arm_tx(S->tx_selection);
        else if (slot == 2 && S->mode != MODE_JS8) ft8_app_arm_tx(FT8_TX_CQ);
        else if (slot == 3 && S->mode != MODE_JS8) ft8_ui_open_kb(KB_DX_CALL, "DX CALL", S->dx_call, 12u);
        else if (slot == 4) {
            if (S->mode == MODE_JS8) ft8_ui_open_kb(KB_FREE_TEXT, "JS8 TEXT", S->js8_text, JS8_TEXT_CHARS - 1u);
            else ft8_ui_open_kb(KB_FREE_TEXT, "FREE TEXT", S->cfg.free_text, 13u);
        }
    } else if (S->cur_page == PAGE_BANDS) {
        if (slot == 1)      ft8_app_apply_avg_dt();
        else if (slot == 2) ft8_app_align_toggle();
        else if (slot == 3) { fxp_cat_set_mode(K, 0u, FXP_MODE_DATA_U); fxp_cat_set_filter_hz(K, 3000u); }
        else if (slot == 4) ft8_app_save_cfg(1);
    } else if (S->cur_page == PAGE_SETUP) {
        if (slot == 1)      ft8_app_save_cfg(1);
        else if (slot == 2) { ft8_log_refresh_recent(); ft8_app_refresh_row_flags(); ft8_app_toast("LOG RELOADED", 1000u); }
        else if (slot == 3) ft8_app_reset_defaults();
        else if (slot == 4) ft8_ui_open_kb(KB_DX_CALL, "DX CALL", S->dx_call, 12u);
    }
    S->ui_dirty = 1u;
}

static void handle_operate_touch(int x, int y)
{
    int cy = y - FXP_BODY_Y;
    if (cy >= 0 && cy < FT8_ZONE_A_H && x >= FT8_WF_X) {
        int hz = 200 + ((x - FT8_WF_X) * 2800) / FT8_WF_W;
        if (hz < 200) hz = 200;
        if (hz > 2800) hz = 2800;
        S->rx_offset_hz = (uint16_t)hz;
        if (!S->cfg.tx_hold)
            S->cfg.tx_offset_hz = (uint16_t)hz;
        S->ui_dirty = 1u;
        return;
    }
    if (cy >= FT8_ZONE_B_Y && cy < FT8_ZONE_C_Y) {
        ft8_app_toggle_view_mode();
        return;
    }
    if (cy >= FT8_ZONE_C_Y && cy < FT8_CANVAS_H) {
        if (S->cfg.view_mode == 0u) {
            int col = (x >= 400) ? 1 : 0;
            S->focus_col = (uint8_t)col;
            int row_h = FT8_ZONE_C_H / FT8_SPLIT_ROWS;
            int r = (cy - FT8_ZONE_C_Y) / row_h;
            int start = (int)S->slot_scroll[col];
            if (start < 0) start = 0;
            int idx = start + r;
            if (r >= 0 && r < FT8_SPLIT_ROWS && idx >= 0 && idx < (int)S->slot_total[col]) {
                if (!S->slot_rows[col][idx].is_sep) {
                    S->focus_row = (int16_t)(col * FT8_MAX_RESULTS + idx);
                    ft8_app_on_row_select(&S->slot_rows[col][idx], S->cfg.tap_mode == 0u);
                }
            }
            S->ui_dirty = 1u;
        } else {
            int row_h = FT8_ZONE_C_H / FT8_WIDE_ROWS;
            int r = (cy - FT8_ZONE_C_Y) / row_h;
            int start = (int)S->wide_scroll;
            if (start < 0) start = 0;
            int idx = start + r;
            if (r >= 0 && r < FT8_WIDE_ROWS && idx >= 0 && idx < (int)S->wide_count) {
                if (!S->wide_rows[idx].is_sep) {
                    S->focus_row = (int16_t)idx;
                    ft8_app_on_row_select(&S->wide_rows[idx], S->cfg.tap_mode == 0u);
                    S->ui_dirty = 1u;
                }
            }
        }
        return;
    }
    if (y >= 374 && y < 428) {
        if (in_rect(x, y, 442, 374, 114, 54)) {
            ft8_app_toggle_tx_slot();
            ft8_app_save_cfg(0);
        } else if (in_rect(x, y, 562, 374, 114, 54)) {
            S->cfg.tx_hold ^= 1u;
            ft8_app_save_cfg(0);
            S->ui_dirty = 1u;
        } else if (in_rect(x, y, 682, 374, 114, 54)) {
            S->cfg.sort_mode = (uint8_t)((S->cfg.sort_mode + 1u) % 3u);
            ft8_app_full_rebuild_queue();
            ft8_app_save_cfg(0);
            S->ui_dirty = 1u;
        }
        K->input.beep(1u);
    }
}

void ft8_ui_handle_touch(uint8_t act, int x, int y)
{
    if (!K || !S)
        return;
    if (act == FXP_TOUCH_DOWN) {
        S->touch_seen_down = 1u;
        return;
    }
    if (act != FXP_TOUCH_UP || !S->touch_seen_down)
        return;
    S->touch_seen_down = 0u;

    if (S->tx_phase != FT8_TX_IDLE && y >= FXP_SOFTBAR_Y && x / (FXP_SCREEN_W / 6) == 5) {
        handle_softbar_touch(5);
        return;
    }
    if (S->kb_target != KB_NONE) {
        handle_kb_touch(x, y);
        return;
    }
    if (S->log_detail_open) {
        if (in_rect(x, y, 86, 340, 138, 40)) {
            ft8_log_scroll_sel(-1);
            K->input.beep(1u);
        } else if (in_rect(x, y, 236, 340, 138, 40)) {
            ft8_log_scroll_sel(1);
            K->input.beep(1u);
        } else if (in_rect(x, y, 386, 340, 156, 40)) {
            const struct ft8_log_entry *q = ft8_log_filtered_get(S->log_band_filter, (unsigned)S->log_sel);
            if (q && q->call[0]) {
                fxp_rt_strlcpy(S->dx_call, q->call, sizeof(S->dx_call));
                fxp_rt_strlcpy(S->dx_grid, q->grid, sizeof(S->dx_grid));
                ft8_app_toast("DX SET FROM LOG", 1100u);
            }
            S->log_detail_open = 0u;
            K->input.beep(2u);
            S->ui_dirty = 1u;
        } else if (in_rect(x, y, 554, 340, 160, 40) || !in_rect(x, y, 70, 72, 660, 324)) {
            S->log_detail_open = 0u;
            K->input.beep(1u);
            S->ui_dirty = 1u;
        }
        return;
    }
    if (S->js8_detail[0]) {
        S->js8_detail[0] = '\0';
        S->ui_dirty = 1u;
        return;
    }

    if (y >= 5 && y < 31 && x >= 408 && x < 408 + 56 * MODE_COUNT && (x - 408) % 56 < 52) {
        ft8_app_select_mode((enum ft8_mode)((x - 408) / 56));
        K->input.beep(1u);
        return;
    }

    if (y >= FXP_SOFTBAR_Y) {
        int slot = x / (FXP_SCREEN_W / 6);
        if (slot >= 0 && slot < 6)
            handle_softbar_touch(slot);
        return;
    }

    if (S->cur_page == PAGE_OPERATE) {
        handle_operate_touch(x, y);
    } else if (S->cur_page == PAGE_TX) {
        if (S->mode == MODE_JS8 && in_rect(x, y, 22, 78, 432, 50)) {
            ft8_ui_open_kb(KB_FREE_TEXT, "JS8 TEXT", S->js8_text, JS8_TEXT_CHARS - 1u);
            K->input.beep(1u);
            return;
        }
        for (unsigned i = 0u; S->mode != MODE_JS8 && i < FT8_TX_MESSAGES; ++i) {
            if (in_rect(x, y, 22, 78 + (int)i * 38, 432, 34)) {
                ft8_app_arm_tx(i);
                K->input.beep(1u);
                return;
            }
        }
        if (in_rect(x, y, 28, 372, 68, 36)) {
            int hz = (int)S->cfg.tx_offset_hz - 50;
            if (hz < FT8_TX_MIN_HZ) hz = FT8_TX_MIN_HZ;
            S->cfg.tx_offset_hz = (uint16_t)hz;
            ft8_app_save_cfg(0);
            K->input.beep(1u);
            S->ui_dirty = 1u;
        } else if (in_rect(x, y, 380, 372, 68, 36)) {
            int hz = (int)S->cfg.tx_offset_hz + 50;
            if (hz > FT8_TX_MAX_HZ) hz = FT8_TX_MAX_HZ;
            S->cfg.tx_offset_hz = (uint16_t)hz;
            ft8_app_save_cfg(0);
            K->input.beep(1u);
            S->ui_dirty = 1u;
        } else if (S->mode != MODE_JS8 && in_rect(x, y, 486, 78, 292, 42)) {
            S->cfg.auto_qso ^= 1u;
            ft8_app_save_cfg(0);
            K->input.beep(1u);
            S->ui_dirty = 1u;
        } else if (S->mode != MODE_JS8 && in_rect(x, y, 486, 128, 292, 42)) {
            ft8_app_toggle_full_auto();
            K->input.beep(1u);
        }
    } else if (S->cur_page == PAGE_BANDS) {
        for (unsigned i = 0u; i < 10u; ++i) {
            int bx = 24 + (int)(i & 1u) * 186;
            int by = 78 + (int)(i >> 1) * 68;
            if (in_rect(x, y, bx, by, 174, 58)) {
                ft8_app_select_band(i);
                K->input.beep(1u);
                return;
            }
        }
        if (in_rect(x, y, 420, 142, 172, 42)) {
            ft8_app_apply_avg_dt();
            K->input.beep(1u);
        } else if (in_rect(x, y, 604, 142, 172, 42)) {
            ft8_app_align_toggle();
            K->input.beep(1u);
        } else if (in_rect(x, y, 426, 214, 68, 30)) {
            ft8_app_apply_offset_delta((int32_t)S->cfg.time_offset_ms - 100);
            K->input.beep(1u);
        } else if (in_rect(x, y, 702, 214, 68, 30)) {
            ft8_app_apply_offset_delta((int32_t)S->cfg.time_offset_ms + 100);
            K->input.beep(1u);
        } else if (in_rect(x, y, 426, 280, 68, 30)) {
            int tz = (int)S->cfg.utc_tz_min - 30;
            if (tz < -720) tz = -720;
            S->cfg.utc_tz_min = (int16_t)tz;
            ft8_app_save_cfg(0);
            K->input.beep(1u);
            S->ui_dirty = 1u;
        } else if (in_rect(x, y, 702, 280, 68, 30)) {
            int tz = (int)S->cfg.utc_tz_min + 30;
            if (tz > 840) tz = 840;
            S->cfg.utc_tz_min = (int16_t)tz;
            ft8_app_save_cfg(0);
            K->input.beep(1u);
            S->ui_dirty = 1u;
        } else if (in_rect(x, y, 420, 328, 356, 44)) {
            ft8_app_reset_offset();
            K->input.beep(1u);
        } else if (S->mode == MODE_FT8 && S->dec_task >= 0 && ft8_dsp_deep_available(S->dsp) &&
                   in_rect(x, y, 420, 378, 356, 36)) {
            S->deep_decode ^= 1u;
            S->cfg.deep_decode = S->deep_decode;
            ft8_app_save_cfg(0);
            S->ui_dirty = 1u;
            K->input.beep(1u);
        }
    } else if (S->cur_page == PAGE_SETUP) {
        if (in_rect(x, y, 24, 76, 174, 46)) {
            ft8_ui_open_kb(KB_MY_CALL, "MY CALL", S->cfg.my_call, 12u);
            K->input.beep(1u);
        } else if (in_rect(x, y, 210, 76, 174, 46)) {
            ft8_ui_open_kb(KB_MY_GRID, "MY GRID", S->cfg.my_grid, 6u);
            K->input.beep(1u);
        } else if (in_rect(x, y, 30, 150, 68, 28)) {
            if (S->cfg.retries > 1u) S->cfg.retries--;
            ft8_app_save_cfg(0);
            K->input.beep(1u); S->ui_dirty = 1u;
        } else if (in_rect(x, y, 124, 150, 68, 28)) {
            if (S->cfg.retries < 20u) S->cfg.retries++;
            ft8_app_save_cfg(0);
            K->input.beep(1u); S->ui_dirty = 1u;
        } else if (in_rect(x, y, 216, 150, 68, 28)) {
            if (S->cfg.cq_rounds > 0) S->cfg.cq_rounds--;
            S->full_cq_left = S->cfg.cq_rounds;
            ft8_app_save_cfg(0);
            K->input.beep(1u); S->ui_dirty = 1u;
        } else if (in_rect(x, y, 310, 150, 68, 28)) {
            if (S->cfg.cq_rounds < 20) S->cfg.cq_rounds++;
            S->full_cq_left = S->cfg.cq_rounds;
            ft8_app_save_cfg(0);
            K->input.beep(1u); S->ui_dirty = 1u;
        } else if (in_rect(x, y, 24, 188, 174, 42)) {
            S->cfg.full_target_mode ^= 1u;
            ft8_app_full_rebuild_queue();
            ft8_app_save_cfg(0);
            K->input.beep(1u); S->ui_dirty = 1u;
        } else if (in_rect(x, y, 210, 188, 174, 42)) {
            S->cfg.full_chase_rr73 ^= 1u;
            ft8_app_full_rebuild_queue();
            ft8_app_save_cfg(0);
            K->input.beep(1u); S->ui_dirty = 1u;
        } else if (in_rect(x, y, 24, 236, 174, 42)) {
            S->cfg.full_auto_cq ^= 1u;
            ft8_app_save_cfg(0);
            K->input.beep(1u); S->ui_dirty = 1u;
        } else if (in_rect(x, y, 210, 236, 174, 42)) {
            S->cfg.end_with_rr73 ^= 1u;
            ft8_app_save_cfg(0);
            K->input.beep(1u); S->ui_dirty = 1u;
        } else if (in_rect(x, y, 24, 284, 360, 42)) {
            S->cfg.tap_mode ^= 1u;
            ft8_app_save_cfg(0);
            K->input.beep(1u); S->ui_dirty = 1u;
        } else if (in_rect(x, y, 24, 332, 360, 42)) {
            ft8_app_toggle_view_mode();
            ft8_app_save_cfg(0);
            K->input.beep(1u);
        } else if (in_rect(x, y, 694, 48, 84, 24)) {
            ft8_log_cycle_band_filter();
            K->input.beep(1u);
        } else if (in_rect(x, y, 418, 384, 96, 32)) {
            ft8_log_scroll_sel(-5);
            K->input.beep(1u);
        } else if (in_rect(x, y, 520, 384, 156, 32)) {
            if (ft8_log_filtered_count(S->log_band_filter) > 0u) {
                S->log_detail_open = 1u;
                S->ui_dirty = 1u;
            }
            K->input.beep(1u);
        } else if (in_rect(x, y, 682, 384, 96, 32)) {
            ft8_log_scroll_sel(5);
            K->input.beep(1u);
        } else if (x >= 418 && x < 778 && y >= 98 && y < 377) {
            int row = (y - 98) / 31;
            unsigned fcount = ft8_log_filtered_count(S->log_band_filter);
            int idx = (int)S->log_scroll + row;
            if (row >= 0 && row < FT8_LOG_VIS_ROWS && idx >= 0 && (unsigned)idx < fcount) {
                if (S->log_sel == (int16_t)idx) {
                    S->log_detail_open = 1u;
                } else {
                    S->log_sel = (int16_t)idx;
                    S->log_detail_open = 1u;
                }
                K->input.beep(1u);
                S->ui_dirty = 1u;
            }
        }
    }
}
