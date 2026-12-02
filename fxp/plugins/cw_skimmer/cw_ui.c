#include "cw_app.h"

static const uint16_t SLOT_COLORS[MAX_SLOTS] = {
    FXP_RGB565(255, 184, 32),
    FXP_RGB565(48, 212, 255),
    FXP_RGB565(72, 232, 132),
    FXP_RGB565(236, 118, 224),
};

static const char *const GAIN_LABELS[4] = { "AUTO", "+6dB", "+12dB", "-6dB" };

enum {
    CW_SMALL_FONT = 16,
    CW_LABEL_FONT = 20,
    CW_TEXT_FONT  = 24,
    KB_VISIBLE_COLS = 42,
    KB_TOTAL_KEYS = 53, /* 40 chars + 7 macros + 6 actions */
};

static const char *const MODE_NAMES[12] = {
    "LSB", "USB", "CW-L", "CW-U", "AM", "AM-N",
    "FM", "FM-N", "DATA-L", "DATA-U", "C4FM", "D-FM"
};

static int in_rect(int x, int y, int rx, int ry, int rw, int rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

static int hz_to_y_range(int hz, int lo_hz, int hi_hz, int y_top, int h)
{
    if (hz < lo_hz) hz = lo_hz;
    if (hz > hi_hz) hz = hi_hz;
    int span = hi_hz - lo_hz;
    if (span <= 0) span = 1;
    return y_top + (h - 1) - ((hz - lo_hz) * (h - 1)) / span;
}

static void draw_centered_label(struct fxp_surface *dst, int x, int y, int w, int h,
                                const char *lbl, int font, uint16_t fg)
{
    int glyph_w = (font == CW_SMALL_FONT) ? 9 : 12;
    int tw = (int)fxp_rt_strlen(lbl) * glyph_w;
    K->gfx.text(dst, x + (w - tw) / 2, y + (h - font) / 2,
                lbl, (uint8_t)font, fg, 0u, FXP_GFX_TRANSPARENT);
}

static void draw_focus_frame(struct fxp_surface *dst, int x, int y, int w, int h)
{
    K->gfx.rect(dst, x, y, w, h, FXP_COL_FOCUS);
    if (w > 2 && h > 2)
        K->gfx.rect(dst, x + 1, y + 1, w - 2, h - 2, FXP_COL_FOCUS);
}

static void draw_btn(struct fxp_surface *dst, int x, int y, int w, int h,
                     const char *lbl, uint16_t bg, uint16_t fg, uint16_t border, int focused)
{
    K->gfx.round_card(dst, x, y, w, h, 4, bg, bg, focused ? FXP_COL_FOCUS : border, focused);
    if (focused)
        draw_focus_frame(dst, x, y, w, h);
    draw_centered_label(dst, x, y, w, h, lbl, CW_LABEL_FONT, fg);
}

static void draw_small_pill(struct fxp_surface *dst, int x, int y, int w, int h,
                            const char *lbl, uint16_t bg, uint16_t fg, uint16_t border, int focused)
{
    K->gfx.round_card(dst, x, y, w, h, 4, bg, FXP_COL_PANEL, focused ? FXP_COL_FOCUS : border, focused);
    if (focused)
        draw_focus_frame(dst, x, y, w, h);
    draw_centered_label(dst, x, y, w, h, lbl, CW_SMALL_FONT, fg);
}

void cw_ui_init_tables(struct cw_app *app)
{
    static const uint8_t stops[6][4] = {
        {0,   0,   0,   0},
        {48,  10,  28,  78},
        {108, 0,   128, 178},
        {164, 24,  224, 152},
        {216, 255, 204, 28},
        {255, 255, 250, 240}
    };
    for (int i = 0; i < 256; ++i) {
        int p = 0;
        while (p < 4 && i > stops[p + 1][0])
            ++p;
        int dv = stops[p + 1][0] - stops[p][0];
        int w = i - stops[p][0];
        uint32_t r = (uint32_t)(stops[p][1] + ((stops[p + 1][1] - stops[p][1]) * w) / dv);
        uint32_t g = (uint32_t)(stops[p][2] + ((stops[p + 1][2] - stops[p][2]) * w) / dv);
        uint32_t b = (uint32_t)(stops[p][3] + ((stops[p + 1][3] - stops[p][3]) * w) / dv);
        app->wf_lut[i] = FXP_RGB565(r, g, b);
    }
    for (int row = 0; row < WF_H; ++row) {
        uint32_t q8 = ((uint32_t)(WF_H - 1 - row) * (WF_BINS - 1u) * 256u) / (WF_H - 1u);
        uint32_t b0 = q8 >> 8;
        app->bin_lo[row] = (uint8_t)(b0 >= WF_BINS - 1u ? WF_BINS - 1u : b0);
        app->bin_hi[row] = (uint8_t)(b0 >= WF_BINS - 1u ? WF_BINS - 1u : b0 + 1u);
        app->bin_fr_q8[row] = (uint8_t)(b0 >= WF_BINS - 1u ? 0u : (q8 & 0xFFu));
    }
}

/* ---- Focus visibility & cycling helpers -------------------------------- */

static int focus_is_visible(uint8_t id, int is_tx)
{
    if (id >= CW_FOC_COUNT)
        return 0;
    if (is_tx)
        return id >= CW_FOC_SK_BACK && id <= CW_FOC_SK_SAVE;
    if (!S->has_scope && (id == CW_FOC_VIEW || id == CW_FOC_SPAN || id == CW_FOC_SNAP))
        return 0;
    return 1;
}

static void ensure_valid_focus(int is_tx)
{
    if (!S)
        return;
    if (focus_is_visible(S->focus_id, is_tx))
        return;
    for (uint8_t i = 0u; i < CW_FOC_COUNT; ++i) {
        uint8_t cand = (uint8_t)((S->focus_id + i) % CW_FOC_COUNT);
        if (focus_is_visible(cand, is_tx)) {
            S->focus_id = cand;
            return;
        }
    }
    S->focus_id = CW_FOC_SK_SEND;
}

/* ---- TopBar & SoftBar -------------------------------------------------- */

static void draw_topbar(struct fxp_surface *dst, const struct fxp_radio_state *rs,
                        const struct fxp_datetime *dt, uint8_t tx_st, uint8_t hold)
{
    K->gfx.fill_rect(dst, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H, FXP_COL_TOPBAR);

    int is_tx = rs->is_tx;
    K->gfx.fill_rect(dst, 8, 6, 44, 24, is_tx ? FXP_COL_RED : FXP_COL_GREEN);
    draw_centered_label(dst, 8, 6, 44, 24, is_tx ? "TX" : "RX", CW_LABEL_FONT, FXP_COL_BLACK);

    uint64_t vfo = rs->active_vfo ? rs->vfo_b_hz : rs->vfo_a_hz;
    char fbuf[24];
    uint32_t mhz = (uint32_t)(vfo / 1000000ull);
    uint32_t khz = (uint32_t)((vfo / 1000ull) % 1000ull);
    uint32_t hz  = (uint32_t)(vfo % 1000ull);
    fxp_rt_snprintf(fbuf, sizeof(fbuf), "%u.%03u.%03u", (unsigned)mhz, (unsigned)khz, (unsigned)hz);
    K->gfx.text(dst, 60, 6, fbuf, CW_TEXT_FONT, FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);

    const char *mname = (rs->mode < 12u) ? MODE_NAMES[rs->mode] : "USB";
    char mbuf[24];
    uint16_t pitch = rs->cw_pitch_hz ? rs->cw_pitch_hz : 700u;
    fxp_rt_snprintf(mbuf, sizeof(mbuf), "%s %uHz", mname, (unsigned)pitch);
    K->gfx.text(dst, 250, 8, mbuf, CW_LABEL_FONT, FXP_COL_MUTED, 0u, FXP_GFX_TRANSPARENT);

    K->gfx.text(dst, 424, 8, "CW SKIMMER", CW_LABEL_FONT, FXP_COL_ACCENT, 0u, FXP_GFX_TRANSPARENT);

    const char *b_txt = "CW RX";
    uint16_t b_bg = FXP_COL_PANEL_ALT;
    uint16_t b_fg = FXP_COL_ACCENT;
    if (tx_st != CW_TX_IDLE && !is_tx) {
        b_txt = "CW SEND";
    } else if (tx_st == CW_TX_HW_CW) {
        b_txt = "HW CW TX";
        b_bg = FXP_COL_RED;
        b_fg = FXP_COL_BLACK;
    } else if (tx_st == CW_TX_STREAM || tx_st == CW_TX_DRAINING) {
        b_txt = "AF CW TX";
        b_bg = FXP_COL_RED;
        b_fg = FXP_COL_BLACK;
    } else if (rs->is_tx) {
        b_txt = "RADIO TX";
        b_bg = FXP_COL_RED;
        b_fg = FXP_COL_BLACK;
    } else if (hold) {
        b_txt = "HOLD";
        b_bg = FXP_COL_AMBER;
        b_fg = FXP_COL_BLACK;
    }
    K->gfx.fill_rect(dst, 572, 6, 110, 24, b_bg);
    draw_centered_label(dst, 572, 6, 110, 24, b_txt, CW_LABEL_FONT, b_fg);

    char clk[16];
    fxp_rt_snprintf(clk, sizeof(clk), "%02u:%02u:%02uZ",
                    (unsigned)dt->hour, (unsigned)dt->min, (unsigned)dt->sec);
    K->gfx.text(dst, 688, 8, clk, CW_LABEL_FONT, FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
}

static void draw_softbar(struct fxp_surface *dst, uint8_t tx_st, uint8_t hold)
{
    K->gfx.fill_rect(dst, 0, FXP_SOFTBAR_Y, FXP_SCREEN_W, FXP_SOFTBAR_H, FXP_COL_TOPBAR);

    int is_tx = (tx_st != CW_TX_IDLE);
    const char *lbl[6] = {
        "BACK",
        "QSY",
        hold ? "RESUME" : "HOLD",
        "CLEAR",
        is_tx ? "STOP TX" : "SEND",
        "SAVE TXT"
    };
    uint16_t bg[6] = {
        FXP_COL_PANEL_ALT,
        FXP_COL_PANEL,
        hold ? FXP_COL_AMBER : FXP_COL_PANEL,
        FXP_COL_PANEL,
        is_tx ? FXP_COL_RED : FXP_COL_ACCENT,
        FXP_COL_PANEL_ALT
    };
    uint16_t fg[6] = {
        FXP_COL_TEXT,
        FXP_COL_FOCUS,
        hold ? FXP_COL_BLACK : FXP_COL_TEXT,
        FXP_COL_TEXT,
        FXP_COL_BLACK,
        FXP_COL_TEXT
    };

    for (int i = 0; i < 6; ++i) {
        int bx = i * (FXP_SCREEN_W / 6) + 3;
        int bw = (FXP_SCREEN_W / 6) - 6;
        int foc = (!S->kb_open && S->focus_id == (uint8_t)(CW_FOC_SK_BACK + i));
        int act = foc || (i == 4 && is_tx) || (i == 2 && hold);
        K->gfx.round_card(dst, bx, FXP_SOFTBAR_Y + 5, bw, FXP_SOFTBAR_H - 10, 4,
                          bg[i], bg[i], act ? FXP_COL_FOCUS : FXP_COL_BORDER, act);
        if (foc)
            draw_focus_frame(dst, bx, FXP_SOFTBAR_Y + 5, bw, FXP_SOFTBAR_H - 10);
        draw_centered_label(dst, bx, FXP_SOFTBAR_Y + 5, bw, FXP_SOFTBAR_H - 10,
                            lbl[i], CW_LABEL_FONT, fg[i]);
    }
}

/* ---- Left Header Bar --------------------------------------------------- */

static void draw_waterfall_header(struct fxp_surface *dst, const struct fxp_radio_state *rs, int transmitting)
{
    const int y = CW_BODY_Y;
    K->gfx.fill_rect(dst, 0, y, DIV_X, WF_TOP, FXP_RGB565(16, 24, 38));
    if (transmitting) {
        uint8_t po = 0;
        uint16_t swr = 0;
        char swr_lbl[12] = "SWR --";
        char set_lbl[16] = "SET --";
        if (K->radio.get_tx_meter && K->radio.get_tx_meter(&po, &swr)) {
            if (swr == 999u)
                fxp_rt_strlcpy(swr_lbl, "SWR >9.9", sizeof(swr_lbl));
            else if (swr)
                fxp_rt_snprintf(swr_lbl, sizeof(swr_lbl), "SWR %u.%02u", (unsigned)(swr / 100u),
                                (unsigned)(swr % 100u));
        }
        if (rs->tx_power_deciwatts) {
            const unsigned dw = rs->tx_power_deciwatts;
            if (dw % 10u == 0u)
                fxp_rt_snprintf(set_lbl, sizeof(set_lbl), "SET %uW", dw / 10u);
            else
                fxp_rt_snprintf(set_lbl, sizeof(set_lbl), "SET %u.%uW", dw / 10u, dw % 10u);
        }
        K->gfx.text(dst, 5, y + 1, swr_lbl, CW_LABEL_FONT,
                    swr >= 300u ? FXP_COL_RED : FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
        K->gfx.text(dst, 110, y + 1, "PO", CW_LABEL_FONT, FXP_COL_ACCENT, 0u, FXP_GFX_TRANSPARENT);
        K->gfx.rect(dst, 137, y + 4, 64, 14, FXP_COL_BORDER);
        if (po)
            K->gfx.fill_rect(dst, 139, y + 6, (po * 60u + 254u) / 255u, 10, FXP_COL_AMBER);
        K->gfx.text(dst, 209, y + 1, set_lbl, CW_LABEL_FONT, FXP_COL_MUTED, 0u, FXP_GFX_TRANSPARENT);
        return;
    }

    int f_gain = (!S->kb_open && S->focus_id == CW_FOC_GAIN);
    if (!S->has_scope) {
        K->gfx.text(dst, 5, y + 1, "CW FFT", CW_LABEL_FONT, FXP_COL_ACCENT, 0u, FXP_GFX_TRANSPARENT);
        K->gfx.rect(dst, 99, y + 4, 162, 13, FXP_COL_BORDER);
        uint8_t af_px = __atomic_load_n(&S->af_smooth_px, __ATOMIC_RELAXED);
        int bar_px = ((int)af_px * 156) / 160;
        if (bar_px > 156) bar_px = 156;
        if (bar_px > 0)
            K->gfx.fill_rect(dst, 102, y + 7, bar_px, 7, bar_px < 100 ? FXP_COL_GREEN : FXP_COL_AMBER);
        draw_small_pill(dst, 266, y + 1, 51, 20, GAIN_LABELS[S->gain_mode & 3u],
                        FXP_COL_PANEL_ALT, FXP_COL_ACCENT, FXP_COL_ACCENT, f_gain);
        return;
    }

    static const char *const VIEW_NAMES[CW_VIEW_COUNT] = { "DUAL", "RF" };
    int f_view = (!S->kb_open && S->focus_id == CW_FOC_VIEW);
    int f_span = (!S->kb_open && S->focus_id == CW_FOC_SPAN);
    int f_snap = (!S->kb_open && S->focus_id == CW_FOC_SNAP);

    draw_small_pill(dst, 2, y + 1, 46, 20, VIEW_NAMES[S->view_mode % CW_VIEW_COUNT],
                    FXP_RGB565(34, 44, 62), FXP_COL_FOCUS, FXP_COL_FOCUS, f_view);
    draw_small_pill(dst, 51, y + 1, 58, 20, cw_app_rf_span_label(S->rf_span_idx),
                    FXP_COL_PANEL_ALT, FXP_COL_ACCENT, FXP_COL_ACCENT, f_span);
    draw_small_pill(dst, 112, y + 1, 48, 20, "SNAP",
                    S->rf_snap ? FXP_RGB565(18, 64, 38) : FXP_COL_PANEL_ALT,
                    S->rf_snap ? FXP_COL_GREEN : FXP_COL_MUTED,
                    S->rf_snap ? FXP_COL_GREEN : FXP_COL_BORDER, f_snap);

    /* Compact AF meter bar (x=164..261, w=98) */
    K->gfx.rect(dst, 164, y + 4, 98, 13, FXP_COL_BORDER);
    uint8_t af_px = __atomic_load_n(&S->af_smooth_px, __ATOMIC_RELAXED);
    int bar_px = ((int)af_px * 92) / 160;
    if (bar_px > 92) bar_px = 92;
    if (bar_px > 0)
        K->gfx.fill_rect(dst, 167, y + 7, bar_px, 7, bar_px < 60 ? FXP_COL_GREEN : FXP_COL_AMBER);
    int pk_px = ((int)S->af_peak_px * 92) / 160;
    if (pk_px > 92) pk_px = 92;
    if (pk_px >= 2)
        K->gfx.fill_rect(dst, 166 + pk_px, y + 6, 2, 9, FXP_COL_TEXT);

    draw_small_pill(dst, 266, y + 1, 51, 20, GAIN_LABELS[S->gain_mode & 3u],
                    FXP_COL_PANEL_ALT, FXP_COL_ACCENT, FXP_COL_ACCENT, f_gain);
}

/* ---- RF Waterfall / Spectrum Helpers ----------------------------------- */

static void fmt_rf_tick(int32_t delta_hz, char *out, size_t cap)
{
    if (delta_hz == 0) {
        fxp_rt_strlcpy(out, "0", cap);
        return;
    }
    char sign = delta_hz > 0 ? '+' : '-';
    int32_t a = delta_hz > 0 ? delta_hz : -delta_hz;
    if (a >= 10000 || a % 1000 == 0)
        fxp_rt_snprintf(out, cap, "%c%dk", sign, (int)(a / 1000));
    else
        fxp_rt_snprintf(out, cap, "%c%d.%d", sign, (int)(a / 1000), (int)((a % 1000) / 100));
}

static void draw_rf_pane_locked(struct fxp_surface *dst, const struct fxp_radio_state *rs,
                                int axis_x, int axis_w, int wf_x, int wf_w,
                                int spec_x, int spec_w, int rail_x, int rail_w)
{
    const int wf_top_y = CW_BODY_Y + WF_TOP;
    const int wf_bot_y = CW_BODY_Y + WF_BOT;
    const uint32_t span_hz = cw_app_rf_span_hz(S->rf_span_idx);
    const uint64_t vfo = rs->active_vfo ? rs->vfo_b_hz : rs->vfo_a_hz;
    const int compact = (axis_w < 42);

    /* RF Frequency Axis */
    K->gfx.fill_rect(dst, axis_x, wf_top_y, axis_w, CW_BODY_H - WF_TOP, FXP_COL_BLACK);
    for (int i = 0; i < 5; ++i) {
        int row = (i * (WF_H - 1)) / 4;
        int ty = wf_top_y + row;
        K->gfx.fill_rect(dst, axis_x + axis_w - 3, ty, 3, 1,
                         i == 2 ? FXP_COL_FOCUS : FXP_COL_MUTED);
        char lbl[12];
        if (i == 2 && !compact) {
            uint32_t khz = (uint32_t)((vfo / 1000ull) % 1000ull);
            fxp_rt_snprintf(lbl, sizeof(lbl), ".%03u", (unsigned)khz);
        } else {
            int32_t df = ((2 - i) * (int32_t)span_hz) / 4;
            fmt_rf_tick(df, lbl, sizeof(lbl));
        }
        int ly = ty - CW_SMALL_FONT / 2;
        if (ly < wf_top_y) ly = wf_top_y;
        if (ly > wf_bot_y - CW_SMALL_FONT + 1) ly = wf_bot_y - CW_SMALL_FONT + 1;
        K->gfx.text(dst, axis_x + 1, ly, lbl, CW_SMALL_FONT,
                    i == 2 ? FXP_COL_FOCUS : FXP_COL_MUTED, 0u, FXP_GFX_TRANSPARENT);
    }

    /* Vertical RF Waterfall blit (most recent wf_w columns, newest on right) */
    uint16_t *fb = (uint16_t *)dst->pixels;
    int col_start = (int)((S->rf_wf_head + (uint32_t)(RF_WF_W - wf_w)) % RF_WF_W);
    for (int row = 0; row < WF_H; ++row) {
        uint16_t *dst_row = fb + (size_t)(wf_top_y + row) * dst->stride_px + wf_x;
        for (int col = 0; col < wf_w; ++col) {
            int rcol = (col_start + col) % RF_WF_W;
            uint8_t v = S->rf_wf_ring[(size_t)rcol * WF_H + (size_t)row];
            dst_row[col] = S->wf_lut[v];
        }
    }

    /* Filter passband overlay on RF waterfall (when visible >= 2px) */
    uint16_t bw = S->filter_hz ? S->filter_hz : 500u;
    int mid_y = wf_top_y + WF_H / 2;
    if (span_hz <= 50000u) {
        int bw_px = (int)(((uint32_t)bw * (uint32_t)WF_H) / span_hz);
        if (bw_px < 3) bw_px = 3;
        if (bw_px > WF_H) bw_px = WF_H;
        int py0 = mid_y - bw_px / 2;
        if (rs->mode == FXP_MODE_USB || rs->mode == FXP_MODE_DATA_U)
            py0 = mid_y - bw_px;
        else if (rs->mode == FXP_MODE_LSB || rs->mode == FXP_MODE_DATA_L)
            py0 = mid_y;
        if (py0 < wf_top_y) py0 = wf_top_y;
        if (py0 + bw_px > wf_bot_y + 1) bw_px = (wf_bot_y + 1) - py0;
        if (bw_px > 0)
            K->gfx.blend_rect(dst, wf_x, py0, wf_w, bw_px, FXP_COL_ACCENT, 55u);
    }

    /* Center VFO line */
    K->gfx.line(dst, wf_x, mid_y, wf_x + wf_w - 1, mid_y, FXP_COL_FOCUS);
    K->gfx.rect(dst, wf_x, wf_top_y, wf_w, WF_H, FXP_COL_BORDER);

    /* Live Vertical RF Spectrum */
    K->gfx.fill_rect(dst, spec_x, wf_top_y, spec_w, WF_H, FXP_COL_BLACK);
    int plx = spec_x + 1;
    int max_bar = spec_w - 3;
    if (max_bar < 4) max_bar = 4;
    for (int row = 0; row < WF_H; ++row) {
        int clx = spec_x + 1 + ((int)S->rf_spec_live[row] * max_bar) / 255;
        int py = wf_top_y + row;
        if (clx > spec_x + 1)
            K->gfx.fill_rect(dst, spec_x + 1, py, clx - spec_x - 1, 1, FXP_RGB565(18, 68, 96));
        if (row > 0)
            K->gfx.line(dst, plx, py - 1, clx, py, FXP_COL_ACCENT);
        plx = clx;
    }
    K->gfx.line(dst, spec_x + 1, mid_y, spec_x + spec_w - 2, mid_y, FXP_COL_FOCUS);
    K->gfx.rect(dst, spec_x, wf_top_y, spec_w, WF_H, FXP_COL_BORDER);

    /* Optional CH Rail (full-width RF view) */
    if (rail_w > 0) {
        K->gfx.fill_rect(dst, rail_x, wf_top_y, rail_w, WF_H, FXP_RGB565(10, 14, 24));
        int pitch = S->last_pitch_hz ? (int)S->last_pitch_hz : 700;
        int lower = (rs->mode == FXP_MODE_LSB || rs->mode == FXP_MODE_CW_L || rs->mode == FXP_MODE_DATA_L);
        int is_cw = (rs->mode == FXP_MODE_CW_L || rs->mode == FXP_MODE_CW_U);
        for (int i = 0; i < MAX_SLOTS; ++i) {
            const struct cw_ui_slot *sl = &S->slots[i];
            if (!sl->active || !sl->hz)
                continue;
            int32_t df;
            if (is_cw) {
                int32_t d = (int32_t)sl->hz - pitch;
                df = lower ? -d : d;
            } else {
                df = lower ? -(int32_t)sl->hz : (int32_t)sl->hz;
            }
            if (df < -(int32_t)(span_hz / 2u) || df > (int32_t)(span_hz / 2u))
                continue;
            int row = (WF_H - 1) / 2 - (int)(((int64_t)df * (WF_H - 1)) / (int64_t)span_hz);
            if (row < 0) row = 0;
            if (row >= WF_H) row = WF_H - 1;
            int sy = wf_top_y + row;
            int my = sy - 7;
            if (my < wf_top_y + 1) my = wf_top_y + 1;
            if (my > wf_bot_y - 14) my = wf_bot_y - 14;
            int is_sel = ((uint8_t)i == S->selected_slot);
            K->gfx.fill_rect(dst, rail_x + 1, my, rail_w - 2, 14,
                             is_sel ? SLOT_COLORS[i] : FXP_RGB565(22, 34, 52));
            K->gfx.rect(dst, rail_x + 1, my, rail_w - 2, 14, SLOT_COLORS[i]);
            char num[2] = { (char)('1' + i), '\0' };
            draw_centered_label(dst, rail_x + 1, my, rail_w - 2, 14, num, CW_SMALL_FONT,
                                is_sel ? FXP_COL_BLACK : SLOT_COLORS[i]);
        }
    }
}

/* ---- Audio Waterfall / Spectrum Band Helper ---------------------------- */

static void draw_af_band_locked(struct fxp_surface *dst,
                                int axis_x, int axis_w, int wf_x, int wf_w,
                                int spec_x, int spec_w, int gut_x, int gut_w,
                                int y_top, int h)
{
    const int y_bot = y_top + h - 1;
    const int pitch = S->last_pitch_hz ? (int)S->last_pitch_hz : 700;

    if (axis_w > 0) {
        K->gfx.fill_rect(dst, axis_x, y_top, axis_w, h, FXP_COL_BLACK);
        static const char *const tlbl[4] = { "0", "1k", "2k", "3k" };
        for (int i = 0; i < 4; ++i) {
            int ty = hz_to_y_range(i * 1000, 0, 3000, y_top, h);
            K->gfx.fill_rect(dst, axis_x + axis_w - 5, ty, 5, 1, FXP_COL_MUTED);
            int ly = ty - CW_SMALL_FONT / 2;
            if (ly < y_top) ly = y_top;
            if (ly > y_bot - CW_SMALL_FONT + 1) ly = y_bot - CW_SMALL_FONT + 1;
            K->gfx.text(dst, axis_x + 2, ly, tlbl[i], CW_SMALL_FONT,
                        FXP_COL_MUTED, 0u, FXP_GFX_TRANSPARENT);
        }
    }

    /* AF Waterfall blit (most recent wf_w columns, newest on right) */
    uint16_t *fb = (uint16_t *)dst->pixels;
    int col_start = (int)((S->wf_head + (uint32_t)(WF_W - wf_w)) % WF_W);
    for (int row = 0; row < h; ++row) {
        unsigned b0 = S->bin_lo[row];
        unsigned b1 = S->bin_hi[row];
        unsigned fr = S->bin_fr_q8[row];
        unsigned inv = 256u - fr;
        uint16_t *dst_row = fb + (size_t)(y_top + row) * dst->stride_px + wf_x;
        for (int col = 0; col < wf_w; ++col) {
            const uint8_t *rcol = S->wf_ring + (size_t)((col_start + col) % WF_W) * WF_BINS;
            unsigned v = ((unsigned)rcol[b0] * inv + (unsigned)rcol[b1] * fr + 128u) >> 8;
            dst_row[col] = S->wf_lut[v > 255u ? 255u : v];
        }
    }

    /* Real IF filter passband shadow around CW Pitch (SH00;) */
    uint16_t bw = S->filter_hz ? S->filter_hz : 500u;
    int pb_lo = pitch - (int)(bw / 2u);
    int pb_hi = pitch + (int)(bw / 2u);
    if (pb_hi > 0 && pb_lo < 3000) {
        int cy_hi = hz_to_y_range(pb_hi, 0, 3000, y_top, h);
        int cy_lo = hz_to_y_range(pb_lo, 0, 3000, y_top, h);
        if (cy_lo > cy_hi)
            K->gfx.blend_rect(dst, wf_x, cy_hi, wf_w, cy_lo - cy_hi + 1, FXP_COL_ACCENT, 28u);
    }

    /* Compact AF labels inside left edge when axis_w == 0 (DUAL view) */
    if (axis_w == 0) {
        static const char *const clbl[3] = { "1k", "2k", "3k" };
        for (int i = 1; i <= 3; ++i) {
            int ty = hz_to_y_range(i * 1000, 0, 3000, y_top, h);
            K->gfx.fill_rect(dst, wf_x, ty, 4, 1, FXP_COL_MUTED);
            int ly = ty - 7;
            if (ly < y_top + 1) ly = y_top + 1;
            if (ly > y_bot - 15) ly = y_bot - 15;
            K->gfx.text(dst, wf_x + 3, ly, clbl[i - 1], CW_SMALL_FONT,
                        FXP_COL_MUTED, 0u, FXP_GFX_TRANSPARENT);
        }
    }

    /* Live AF Spectrum */
    K->gfx.fill_rect(dst, spec_x, y_top, spec_w, h, FXP_COL_BLACK);
    int plx = spec_x + 1;
    int max_bar = spec_w - 3;
    if (max_bar < 4) max_bar = 4;
    for (int row = 0; row < h; ++row) {
        int clx = spec_x + 1 + ((int)S->spec_live[S->bin_lo[row]] * max_bar) / 255;
        int py = y_top + row;
        if (clx > spec_x + 1)
            K->gfx.fill_rect(dst, spec_x + 1, py, clx - spec_x - 1, 1, FXP_RGB565(18, 68, 96));
        if (row > 0)
            K->gfx.line(dst, plx, py - 1, clx, py, FXP_COL_ACCENT);
        plx = clx;
    }

    /* Pitch, selected slot, and TX cursors */
    if (pitch >= 200 && pitch <= 3000) {
        int py = hz_to_y_range(pitch, 0, 3000, y_top, h);
        K->gfx.blend_rect(dst, wf_x, py - 2, wf_w, 5, FXP_COL_ACCENT, 90u);
    }
    if (S->slots[S->selected_slot].active) {
        int sy = hz_to_y_range((int)S->slots[S->selected_slot].hz, 0, 3000, y_top, h);
        K->gfx.line(dst, wf_x, sy, wf_x + wf_w - 1, sy, SLOT_COLORS[S->selected_slot]);
    }
    int txy = hz_to_y_range((int)cw_app_current_tx_hz(), 0, 3000, y_top, h);
    K->gfx.line(dst, wf_x, txy, spec_x + spec_w - 1, txy, FXP_COL_RED);

    K->gfx.rect(dst, wf_x, y_top, wf_w, h, FXP_COL_BORDER);
    K->gfx.rect(dst, spec_x, y_top, spec_w, h, FXP_COL_BORDER);

    /* Slot Gutter */
    K->gfx.fill_rect(dst, gut_x, y_top, gut_w, h, FXP_RGB565(10, 14, 24));
    int badge_w = gut_w >= 34 ? 24 : (gut_w - 6);
    int badge_x = gut_x + gut_w - badge_w - 2;
    for (int i = 0; i < MAX_SLOTS; ++i) {
        const struct cw_ui_slot *sl = &S->slots[i];
        if (!sl->active)
            continue;
        int sy = hz_to_y_range((int)sl->hz, 0, 3000, y_top, h);
        int my = sy - 8;
        if (my < y_top + 1) my = y_top + 1;
        if (my > y_bot - 16) my = y_bot - 16;
        int is_sel = ((uint8_t)i == S->selected_slot);
        K->gfx.line(dst, gut_x, sy, badge_x, my + 8, SLOT_COLORS[i]);
        K->gfx.round_card(dst, badge_x, my, badge_w, 16, 3,
                          is_sel ? SLOT_COLORS[i] : FXP_RGB565(20, 30, 48),
                          FXP_COL_BLACK, SLOT_COLORS[i], is_sel);
        char num[2] = { (char)('1' + i), '\0' };
        draw_centered_label(dst, badge_x, my, badge_w, 16, num, CW_SMALL_FONT,
                            is_sel ? FXP_COL_BLACK : SLOT_COLORS[i]);
    }
}

/* ---- Main Body --------------------------------------------------------- */

static void draw_body(struct fxp_surface *dst, const struct fxp_radio_state *rs, uint8_t tx_st)
{
    const int by0 = CW_BODY_Y;
    const int wf_top_y = by0 + WF_TOP;
    const int wf_bot_y = by0 + WF_BOT;

    K->gfx.fill_rect(dst, 0, by0, FXP_SCREEN_W, CW_BODY_H, FXP_COL_BG);
    draw_waterfall_header(dst, rs, rs->is_tx || tx_st != CW_TX_IDLE);
    K->gfx.fill_rect(dst, 0, wf_bot_y + 1, DIV_X, CW_BODY_H - (WF_BOT + 1), FXP_COL_BLACK);

    if (S->state_sem > 0)
        K->rtos.sem_wait(S->state_sem, FXP_WAIT_FOREVER);

    if (!S->has_scope) {
        draw_af_band_locked(dst, 0, AXIS_W, WF_X, WF_W, SPEC_X, SPEC_W, GUTTER_X, GUTTER_W,
                            wf_top_y, WF_H);
    } else if (S->view_mode == CW_VIEW_DUAL) {
        draw_rf_pane_locked(dst, rs,
                            DUAL_RF_AXIS_X, DUAL_RF_AXIS_W,
                            DUAL_RF_WF_X, DUAL_RF_WF_W,
                            DUAL_RF_SPEC_X, DUAL_RF_SPEC_W, 0, 0);
        K->gfx.fill_rect(dst, DUAL_SEP_X, wf_top_y, DUAL_SEP_W, WF_H, FXP_RGB565(36, 52, 78));
        draw_af_band_locked(dst, 0, 0,
                            DUAL_AF_WF_X, DUAL_AF_WF_W,
                            DUAL_AF_SPEC_X, DUAL_AF_SPEC_W,
                            DUAL_AF_GUT_X, DUAL_AF_GUT_W,
                            wf_top_y, WF_H);
    } else {
        draw_rf_pane_locked(dst, rs,
                            RF_AXIS_X, RF_AXIS_W,
                            RF_WF_X, RF_WF_W,
                            RF_SPEC_X, RF_SPEC_W,
                            RF_RAIL_X, RF_RAIL_W);
    }

    K->gfx.fill_rect(dst, DIV_X, by0, 2, CW_BODY_H, FXP_RGB565(42, 60, 88));
    K->gfx.fill_rect(dst, RIGHT_X, by0, RIGHT_W, CW_BODY_H, FXP_COL_BLACK);

    /* Right column: 4 decoder cards */
    int any = 0;
    for (int i = 0; i < MAX_SLOTS; ++i) {
        if (S->slots[i].active) {
            any = 1;
            break;
        }
    }

    if (!any && (S->focus_id < CW_FOC_CH1 || S->focus_id > CW_FOC_CH4)) {
        K->gfx.round_card(dst, CARD_X + 8, by0 + 16, CARD_W - 16, 206, 4,
                          FXP_RGB565(22, 32, 50), FXP_COL_BLACK, FXP_COL_ACCENT, 1);
        K->gfx.text(dst, CARD_X + 24, by0 + 32, "CW SKIMMER V2.1", CW_TEXT_FONT,
                    FXP_COL_FOCUS, 0u, FXP_GFX_TRANSPARENT);
        K->gfx.text(dst, CARD_X + 24, by0 + 72, "DUAL RF+AF | FULL RF SCOPE", CW_LABEL_FONT,
                    FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
        K->gfx.text(dst, CARD_X + 24, by0 + 100, "TAP RF TO QSY | SPAN: 5k-100k", CW_LABEL_FONT,
                    FXP_COL_ACCENT, 0u, FXP_GFX_TRANSPARENT);
        K->gfx.text(dst, CARD_X + 24, by0 + 128, "SUB DIAL: SELECT | PRESS: CLICK", CW_LABEL_FONT,
                    FXP_COL_MUTED, 0u, FXP_GFX_TRANSPARENT);
        K->gfx.text(dst, CARD_X + 24, by0 + 156, "TAP TX BOX BELOW TO ENTER CW TX", CW_LABEL_FONT,
                    FXP_COL_MUTED, 0u, FXP_GFX_TRANSPARENT);
    } else {
        for (int i = 0; i < MAX_SLOTS; ++i) {
            const struct cw_ui_slot *sl = &S->slots[i];
            int cy = by0 + 2 + i * CARD_STEP;
            int is_sel = ((uint8_t)i == S->selected_slot);
            int is_foc = (!S->kb_open && S->focus_id == (uint8_t)(CW_FOC_CH1 + i));
            uint16_t accent = SLOT_COLORS[i];
            if (!sl->active) {
                K->gfx.round_card(dst, CARD_X, cy, CARD_W, CARD_H, 4,
                                  FXP_RGB565(14, 20, 32), FXP_COL_BLACK,
                                  (is_sel || is_foc) ? FXP_COL_FOCUS : FXP_COL_BORDER, is_foc);
                if (is_foc)
                    draw_focus_frame(dst, CARD_X, cy, CARD_W, CARD_H);
                char empty_lbl[20];
                fxp_rt_snprintf(empty_lbl, sizeof(empty_lbl), "CH%d  (IDLE)", i + 1);
                K->gfx.text(dst, CARD_X + 16, cy + 26, empty_lbl, CW_LABEL_FONT,
                            is_foc ? FXP_COL_FOCUS : FXP_COL_MUTED, 0u, FXP_GFX_TRANSPARENT);
                continue;
            }
            K->gfx.round_card(dst, CARD_X, cy, CARD_W, CARD_H, 4,
                              is_sel ? FXP_RGB565(28, 42, 64) : FXP_COL_PANEL,
                              FXP_COL_BLACK, (is_sel || is_foc) ? FXP_COL_FOCUS : accent, is_sel || is_foc);
            if (is_foc)
                draw_focus_frame(dst, CARD_X, cy, CARD_W, CARD_H);
            K->gfx.fill_rect(dst, CARD_X + 4, cy + 6, 3, CARD_H - 12, accent);
            uint8_t alpha = sl->live_key ? 255u : (S->key_glow[i] > 45u ? S->key_glow[i] : 45u);
            K->gfx.aa_dot(dst, (float)(CARD_X + 16), (float)(cy + 9), 3.0f, accent, alpha);

            char hdr[32];
            fxp_rt_snprintf(hdr, sizeof(hdr), "%uHz %uWPM", (unsigned)sl->hz, (unsigned)sl->wpm);
            K->gfx.text(dst, CARD_X + 26, cy + 1, hdr, CW_LABEL_FONT,
                        is_sel ? FXP_COL_FOCUS : FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
            K->gfx.fill_rect(dst, CARD_X + CARD_W - 64, cy + 6, S->snr_px[i], 5, accent);

            char pfx[3] = { (char)('1' + i), ':', '\0' };
            draw_btn(dst, CARD_X + 12, cy + 23, 36, 22, pfx, FXP_COL_PANEL_ALT, accent, accent, 0);

            char l1[HIST_COLS + 1], l2[LIVE_COLS + 1];
            unsigned hlen = sl->split_pos;
            unsigned st = sl->scroll_off;
            if (st + HIST_COLS > hlen)
                st = (hlen > HIST_COLS) ? (hlen - HIST_COLS) : 0u;
            unsigned n1 = hlen - st;
            if (n1 > HIST_COLS)
                n1 = HIST_COLS;
            if (n1) {
                fxp_rt_memcpy(l1, sl->text + st, n1);
                l1[n1] = '\0';
                K->gfx.text(dst, CARD_X + 54, cy + 22, l1, CW_TEXT_FONT,
                            FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
            }

            K->gfx.text(dst, CARD_X + 12, cy + 48, ">", CW_TEXT_FONT,
                        sl->live_key ? FXP_COL_GREEN : accent, 0u, FXP_GFX_TRANSPARENT);
            unsigned n2 = (sl->text_len > sl->split_pos) ? (unsigned)(sl->text_len - sl->split_pos) : 0u;
            if (n2 > LIVE_COLS)
                n2 = LIVE_COLS;
            if (n2) {
                fxp_rt_memcpy(l2, sl->text + sl->split_pos, n2);
                l2[n2] = '\0';
                K->gfx.text(dst, CARD_X + 32, cy + 48, l2, CW_TEXT_FONT,
                            FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
            }
        }
    }

    if (S->state_sem > 0)
        K->rtos.sem_signal(S->state_sem);

    /* Bottom TX card */
    int is_tx = (tx_st != CW_TX_IDLE);
    int cy = by0 + TX_CARD_Y;
    int tbox_y = by0 + TX_BOX_Y;
    K->gfx.round_card(dst, CARD_X, cy, CARD_W, TX_CARD_H, 4,
                      is_tx ? FXP_RGB565(46, 18, 26) : FXP_COL_PANEL,
                      FXP_COL_BLACK, is_tx ? FXP_COL_RED : FXP_COL_BORDER, is_tx);
    K->gfx.text(dst, CARD_X + 10, cy + 2, is_tx ? "TX!" : "TX", CW_LABEL_FONT,
                FXP_COL_RED, 0u, FXP_GFX_TRANSPARENT);

    char wl[12], hl[12];
    fxp_rt_snprintf(wl, sizeof(wl), "%uWPM", (unsigned)cw_app_current_tx_wpm());
    fxp_rt_snprintf(hl, sizeof(hl), "%uHz", (unsigned)cw_app_current_tx_hz());
    int f_wpm  = (!S->kb_open && S->focus_id == CW_FOC_TX_WPM);
    int f_tone = (!S->kb_open && S->focus_id == CW_FOC_TX_TONE);
    int f_box  = (!S->kb_open && S->focus_id == CW_FOC_TX_BOX);
    draw_btn(dst, 374, cy + 1, 64, 22, wl, FXP_COL_PANEL_ALT, FXP_COL_ACCENT, FXP_COL_ACCENT, f_wpm);
    uint16_t tone_color = S->cfg.tx_follow_ch ? FXP_COL_FOCUS : FXP_COL_GREEN;
    draw_btn(dst, 444, cy + 1, 104, 22, hl, FXP_COL_PANEL_ALT, tone_color,
             S->cfg.tx_follow_ch ? FXP_COL_FOCUS : tone_color, f_tone);
    static const struct { int16_t x, w; const char *lbl; } MP[3] = {
        {556, 74, "CQ"}, {636, 74, "599"}, {716, 74, "73"}
    };
    for (int i = 0; i < 3; ++i) {
        int fm = (!S->kb_open && S->focus_id == (uint8_t)(CW_FOC_TX_CQ + i));
        draw_btn(dst, MP[i].x, cy + 1, MP[i].w, 22, MP[i].lbl,
                 FXP_COL_PANEL_ALT, FXP_COL_TEXT, FXP_COL_TEXT, fm);
    }

    K->gfx.round_card(dst, TX_BOX_X, tbox_y, TX_BOX_W, TX_BOX_H, 4,
                      FXP_RGB565(10, 14, 24), FXP_COL_BLACK,
                      (is_tx || f_box) ? FXP_COL_FOCUS : FXP_COL_BORDER, f_box);
    if (f_box)
        draw_focus_frame(dst, TX_BOX_X, tbox_y, TX_BOX_W, TX_BOX_H);
    if (!is_tx) {
        size_t len = fxp_rt_strlen(S->cfg.tx_text);
        if (!len) {
            K->gfx.text(dst, TX_BOX_X + 12, tbox_y + 15, "TAP TO ENTER CW TX", CW_LABEL_FONT,
                        FXP_COL_MUTED, 0u, FXP_GFX_TRANSPARENT);
        } else {
            const char *vis = S->cfg.tx_text + (len > TX_VISIBLE_COLS ? len - TX_VISIBLE_COLS : 0u);
            K->gfx.text(dst, TX_BOX_X + 10, tbox_y + 9, vis, CW_TEXT_FONT,
                        FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
        }
    } else {
        uint8_t cidx = S->tx_char_idx;
        const char *start = S->tx_send_buf + (cidx > 16u ? cidx - 10u : 0u);
        char vis[TX_VISIBLE_COLS + 1];
        fxp_rt_strlcpy(vis, start, sizeof(vis));
        K->gfx.text(dst, TX_BOX_X + 10, tbox_y + 9, vis, CW_TEXT_FONT,
                    FXP_COL_FOCUS, 0u, FXP_GFX_TRANSPARENT);
        uint32_t d16 = (S->tx_done_samples > S->tx_total_samples ? S->tx_total_samples : S->tx_done_samples) >> 4;
        uint32_t t16 = (S->tx_total_samples >> 4) | 1u;
        int fw = (int)((d16 * (TX_BOX_W - 8u)) / t16);
        if (fw > 0)
            K->gfx.fill_rect(dst, TX_BOX_X + 4, tbox_y + TX_BOX_H - 6, fw, 3, FXP_COL_RED);
    }
}

/* ---- Virtual Keyboard Modal (touch + SUB dial) ------------------------- */

static const char *const KB_ROWS[4] = {
    "1234567890",
    "QWERTYUIOP",
    "ASDFGHJKL/",
    "ZXCVBNM?.,"
};
static const char *const KB_MACROS[7] = { "CQ", "DE", "599", "TU", "BK", "AR", "73" };

static void draw_keyboard_modal(struct fxp_surface *dst)
{
    K->gfx.blend_rect(dst, 0, FXP_BODY_Y, FXP_SCREEN_W, FXP_BODY_H, FXP_COL_BLACK, 180u);
    K->gfx.round_card(dst, 30, 82, 740, 344, 8, FXP_COL_PANEL, FXP_COL_PANEL, FXP_COL_FOCUS, 1);

    K->gfx.text(dst, 46, 88, "CW TX TEXT (MAX 44)", CW_LABEL_FONT,
                FXP_COL_ACCENT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
    K->gfx.round_card(dst, 46, 112, 708, 36, 4, FXP_COL_BLACK, FXP_COL_BLACK, FXP_COL_BORDER, 0);

    size_t len = fxp_rt_strlen(S->kb_buf);
    const char *tail = S->kb_buf + (len > KB_VISIBLE_COLS ? len - KB_VISIBLE_COLS : 0u);
    char disp[KB_VISIBLE_COLS + 2];
    fxp_rt_snprintf(disp, sizeof(disp), "%s_", tail);
    K->gfx.text(dst, 56, 118, disp, CW_TEXT_FONT, FXP_COL_FOCUS, FXP_COL_BLACK, FXP_GFX_TRANSPARENT);

    for (int r = 0; r < 4; ++r) {
        int ky = 156 + r * 42;
        for (int c = 0; c < 10; ++c) {
            int idx = r * 10 + c;
            char ch_s[2] = { KB_ROWS[r][c], '\0' };
            int kx = 46 + c * 71;
            draw_btn(dst, kx, ky, 66, 36, ch_s, FXP_COL_PANEL_ALT, FXP_COL_TEXT,
                     FXP_COL_BORDER, S->kb_focus_idx == (uint8_t)idx);
        }
    }

    int my = 326;
    for (int i = 0; i < 7; ++i) {
        int mx = 46 + i * 102;
        draw_btn(dst, mx, my, 96, 36, KB_MACROS[i], FXP_RGB565(24, 42, 68),
                 FXP_COL_ACCENT, FXP_COL_BORDER, S->kb_focus_idx == (uint8_t)(40 + i));
    }

    int ay = 372;
    draw_btn(dst, 46,  ay, 112, 40, "SPACE",  FXP_COL_PANEL_ALT, FXP_COL_TEXT,  FXP_COL_BORDER, S->kb_focus_idx == 47u);
    draw_btn(dst, 164, ay, 112, 40, "BKSP",   FXP_COL_PANEL_ALT, FXP_COL_AMBER, FXP_COL_BORDER, S->kb_focus_idx == 48u);
    draw_btn(dst, 282, ay, 112, 40, "CLEAR",  FXP_COL_PANEL_ALT, FXP_COL_RED,   FXP_COL_BORDER, S->kb_focus_idx == 49u);
    draw_btn(dst, 400, ay, 112, 40, "CANCEL", FXP_COL_RED,       FXP_COL_TEXT,  FXP_COL_BORDER, S->kb_focus_idx == 50u);
    draw_btn(dst, 518, ay, 114, 40, "OK",     FXP_COL_GREEN,     FXP_COL_BLACK, FXP_COL_BORDER, S->kb_focus_idx == 51u);
    draw_btn(dst, 638, ay, 116, 40, "SEND",   FXP_COL_ACCENT,    FXP_COL_BLACK, FXP_COL_BORDER, S->kb_focus_idx == 52u);
}

void cw_ui_open_kb(void)
{
    if (!S)
        return;
    fxp_rt_strlcpy(S->kb_buf, S->cfg.tx_text, sizeof(S->kb_buf));
    S->kb_open = 1u;
    S->kb_focus_idx = 51u; /* OK */
    S->ui_dirty = 1u;
}

static void kb_append_char(char c)
{
    size_t l = fxp_rt_strlen(S->kb_buf);
    if (l < TX_MAX_CHARS) {
        S->kb_buf[l] = c;
        S->kb_buf[l + 1u] = '\0';
        K->input.beep(1u);
    } else {
        K->input.beep(3u);
    }
}

static void kb_append_token(const char *tok)
{
    char tmp[TX_MAX_CHARS + 1];
    if (S->kb_buf[0])
        fxp_rt_snprintf(tmp, sizeof(tmp), "%s %s", S->kb_buf, tok);
    else
        fxp_rt_strlcpy(tmp, tok, sizeof(tmp));
    cw_sanitize_text(S->kb_buf, tmp, sizeof(S->kb_buf));
    K->input.beep(1u);
}

static void kb_commit(int send_now)
{
    cw_sanitize_text(S->cfg.tx_text, S->kb_buf, sizeof(S->cfg.tx_text));
    S->kb_open = 0u;
    S->ui_dirty = 1u;
    K->input.beep(2u);
    if (send_now)
        cw_app_handle_send();
}

static void kb_activate_idx(uint8_t idx)
{
    if (idx < 40u) {
        kb_append_char(KB_ROWS[idx / 10u][idx % 10u]);
    } else if (idx < 47u) {
        kb_append_token(KB_MACROS[idx - 40u]);
    } else if (idx == 47u) {
        kb_append_char(' ');
    } else if (idx == 48u) {
        size_t l = fxp_rt_strlen(S->kb_buf);
        if (l > 0u) S->kb_buf[l - 1u] = '\0';
        K->input.beep(1u);
    } else if (idx == 49u) {
        S->kb_buf[0] = '\0';
        K->input.beep(1u);
    } else if (idx == 50u) {
        S->kb_open = 0u;
        K->input.beep(1u);
    } else if (idx == 51u) {
        kb_commit(0);
    } else if (idx == 52u) {
        kb_commit(1);
    }
    S->ui_dirty = 1u;
}

static void handle_kb_touch(int x, int y)
{
    for (int r = 0; r < 4; ++r) {
        int ky = 156 + r * 42;
        for (int c = 0; c < 10; ++c) {
            int kx = 46 + c * 71;
            if (in_rect(x, y, kx, ky, 66, 36)) {
                S->kb_focus_idx = (uint8_t)(r * 10 + c);
                kb_activate_idx(S->kb_focus_idx);
                return;
            }
        }
    }
    for (int i = 0; i < 7; ++i) {
        int mx = 46 + i * 102;
        if (in_rect(x, y, mx, 326, 96, 36)) {
            S->kb_focus_idx = (uint8_t)(40 + i);
            kb_activate_idx(S->kb_focus_idx);
            return;
        }
    }
    int ay = 372;
    if (in_rect(x, y, 46, ay, 112, 40))       { S->kb_focus_idx = 47u; kb_activate_idx(47u); }
    else if (in_rect(x, y, 164, ay, 112, 40)) { S->kb_focus_idx = 48u; kb_activate_idx(48u); }
    else if (in_rect(x, y, 282, ay, 112, 40)) { S->kb_focus_idx = 49u; kb_activate_idx(49u); }
    else if (in_rect(x, y, 400, ay, 112, 40)) { S->kb_focus_idx = 50u; kb_activate_idx(50u); }
    else if (in_rect(x, y, 518, ay, 114, 40)) { S->kb_focus_idx = 51u; kb_activate_idx(51u); }
    else if (in_rect(x, y, 638, ay, 116, 40)) { S->kb_focus_idx = 52u; kb_activate_idx(52u); }
}

/* ---- Shared Control Activation (Touch + SUB Dial Click) ---------------- */

static void activate_focus_id(uint8_t id)
{
    if (!K || !S)
        return;
    struct fxp_radio_state rs;
    K->radio.get_state(&rs);
    int is_tx = (rs.is_tx || __atomic_load_n(&S->tx_state, __ATOMIC_ACQUIRE) != CW_TX_IDLE);

    switch (id) {
    case CW_FOC_VIEW:
        if (!is_tx && S->has_scope) {
            K->input.beep(1u);
            cw_app_cycle_view_mode();
        }
        break;
    case CW_FOC_SPAN:
        if (!is_tx && S->has_scope) {
            K->input.beep(1u);
            cw_app_set_rf_span_idx((uint8_t)((S->rf_span_idx + 1u) % CW_RF_SPAN_COUNT), 1);
        }
        break;
    case CW_FOC_SNAP:
        if (!is_tx && S->has_scope) {
            K->input.beep(1u);
            cw_app_toggle_rf_snap();
        }
        break;
    case CW_FOC_GAIN:
        if (!is_tx) {
            S->gain_mode = (uint8_t)((S->gain_mode + 1u) & 3u);
            K->input.beep(1u);
            S->ui_dirty = 1u;
        }
        break;
    case CW_FOC_CH1:
    case CW_FOC_CH2:
    case CW_FOC_CH3:
    case CW_FOC_CH4:
        S->selected_slot = (uint8_t)(id - CW_FOC_CH1);
        K->input.beep(1u);
        S->ui_dirty = 1u;
        break;
    case CW_FOC_TX_WPM:
        if (is_tx) { K->input.beep(3u); break; }
        S->cfg.tx_wpm_idx = (uint8_t)((S->cfg.tx_wpm_idx + 1u) % 6u);
        K->input.beep(1u);
        S->ui_dirty = 1u;
        break;
    case CW_FOC_TX_TONE:
        if (is_tx) { K->input.beep(3u); break; }
        S->cfg.tx_follow_ch ^= 1u;
        K->input.beep(1u);
        S->ui_dirty = 1u;
        break;
    case CW_FOC_TX_CQ:
        if (is_tx) { K->input.beep(3u); break; }
        K->input.beep(1u);
        cw_app_set_macro_cq();
        break;
    case CW_FOC_TX_599:
        if (is_tx) { K->input.beep(3u); break; }
        K->input.beep(1u);
        cw_sanitize_text(S->cfg.tx_text, "UR 599 599 BK", sizeof(S->cfg.tx_text));
        S->ui_dirty = 1u;
        break;
    case CW_FOC_TX_73:
        if (is_tx) { K->input.beep(3u); break; }
        K->input.beep(1u);
        cw_sanitize_text(S->cfg.tx_text, "TNX 73 TU", sizeof(S->cfg.tx_text));
        S->ui_dirty = 1u;
        break;
    case CW_FOC_TX_BOX:
        if (is_tx) { K->input.beep(3u); break; }
        K->input.beep(1u);
        cw_ui_open_kb();
        break;
    case CW_FOC_SK_BACK:
        K->input.beep(1u);
        if (__atomic_load_n(&S->tx_state, __ATOMIC_ACQUIRE) != CW_TX_IDLE)
            cw_app_abort_tx(1);
        else
            S->running = 0u;
        S->ui_dirty = 1u;
        break;
    case CW_FOC_SK_QSY:
        K->input.beep(1u);
        cw_app_handle_qsy();
        S->ui_dirty = 1u;
        break;
    case CW_FOC_SK_HOLD:
        K->input.beep(1u);
        cw_app_handle_hold();
        S->ui_dirty = 1u;
        break;
    case CW_FOC_SK_CLEAR:
        K->input.beep(1u);
        cw_app_handle_clear();
        S->ui_dirty = 1u;
        break;
    case CW_FOC_SK_SEND:
        K->input.beep(1u);
        cw_app_handle_send();
        S->ui_dirty = 1u;
        break;
    case CW_FOC_SK_SAVE:
        K->input.beep(1u);
        cw_app_handle_save_txt();
        S->ui_dirty = 1u;
        break;
    default:
        break;
    }
}

void cw_ui_focus_step(int delta)
{
    if (!K || !S || !delta)
        return;
    if (S->kb_open) {
        int nxt = ((int)S->kb_focus_idx + (delta > 0 ? 1 : -1)) % KB_TOTAL_KEYS;
        if (nxt < 0) nxt += KB_TOTAL_KEYS;
        S->kb_focus_idx = (uint8_t)nxt;
        S->ui_dirty = 1u;
        return;
    }
    struct fxp_radio_state rs;
    K->radio.get_state(&rs);
    int is_tx = (rs.is_tx || __atomic_load_n(&S->tx_state, __ATOMIC_ACQUIRE) != CW_TX_IDLE);
    int step = delta > 0 ? 1 : -1;
    int cur = (int)S->focus_id;
    for (int tries = 0; tries < CW_FOC_COUNT; ++tries) {
        cur = (cur + step) % CW_FOC_COUNT;
        if (cur < 0) cur += CW_FOC_COUNT;
        if (focus_is_visible((uint8_t)cur, is_tx)) {
            S->focus_id = (uint8_t)cur;
            S->ui_dirty = 1u;
            return;
        }
    }
}

void cw_ui_focus_activate(void)
{
    if (!K || !S)
        return;
    if (S->kb_open) {
        kb_activate_idx(S->kb_focus_idx);
        return;
    }
    struct fxp_radio_state rs;
    K->radio.get_state(&rs);
    int is_tx = (rs.is_tx || __atomic_load_n(&S->tx_state, __ATOMIC_ACQUIRE) != CW_TX_IDLE);
    ensure_valid_focus(is_tx);
    activate_focus_id(S->focus_id);
}

/* ---- AF Tap Helper ----------------------------------------------------- */

static void handle_af_tap_hz(int tap_hz)
{
    if (tap_hz < 50) tap_hz = 50;
    if (tap_hz > 2980) tap_hz = 2980;
    int best = -1, bd = 90;
    if (S->state_sem > 0)
        K->rtos.sem_wait(S->state_sem, FXP_WAIT_FOREVER);
    for (int i = 0; i < MAX_SLOTS; ++i) {
        if (!S->slots[i].active)
            continue;
        int d = (int)S->slots[i].hz - tap_hz;
        if (d < 0) d = -d;
        if (d < bd) {
            bd = d;
            best = i;
        }
    }
    if (S->state_sem > 0)
        K->rtos.sem_signal(S->state_sem);

    if (best >= 0) {
        S->selected_slot = (uint8_t)best;
    } else {
        cw_app_request_preferred_hz((uint16_t)tap_hz);
        if (__atomic_load_n(&S->tx_state, __ATOMIC_ACQUIRE) == CW_TX_IDLE &&
            tap_hz >= 300 && tap_hz <= 2700)
            S->cfg.tx_tone_hz = (uint16_t)tap_hz;
    }
    K->input.beep(1u);
    S->ui_dirty = 1u;
}

/* ---- Touch Dispatcher -------------------------------------------------- */

void cw_ui_handle_touch(uint8_t act, int x, int y)
{
    if (!K || !S || act != FXP_TOUCH_DOWN)
        return;

    if (S->kb_open) {
        handle_kb_touch(x, y);
        return;
    }

    if (y >= FXP_SOFTBAR_Y) {
        int slot = x / (FXP_SCREEN_W / 6);
        if (slot < 0) slot = 0;
        if (slot > 5) slot = 5;
        uint8_t fid = (uint8_t)(CW_FOC_SK_BACK + slot);
        S->focus_id = fid;
        activate_focus_id(fid);
        return;
    }

    int cy = y - CW_BODY_Y;
    if (cy < 0)
        return;

    /* Left Header Controls (cy < WF_TOP) */
    if (x < DIV_X && cy < WF_TOP) {
        if (S->has_scope && x < 50) {
            S->focus_id = CW_FOC_VIEW;
            activate_focus_id(CW_FOC_VIEW);
        } else if (S->has_scope && x < 111) {
            S->focus_id = CW_FOC_SPAN;
            activate_focus_id(CW_FOC_SPAN);
        } else if (S->has_scope && x < 163) {
            S->focus_id = CW_FOC_SNAP;
            activate_focus_id(CW_FOC_SNAP);
        } else if (x >= 264) {
            S->focus_id = CW_FOC_GAIN;
            activate_focus_id(CW_FOC_GAIN);
        }
        return;
    }

    /* Left Plot Area (cy in WF_TOP..WF_BOT) */
    if (x < DIV_X && cy >= WF_TOP && cy <= WF_BOT) {
        if (!S->has_scope) {
            int tap_hz = ((WF_BOT - cy) * 3000) / (WF_H - 1);
            handle_af_tap_hz(tap_hz);
            return;
        }
        if (S->view_mode == CW_VIEW_RF) {
            K->input.beep(1u);
            cw_app_rf_qsy_at_row(cy - WF_TOP);
            S->ui_dirty = 1u;
            return;
        }
        if (x < DUAL_SEP_X) {
            K->input.beep(1u);
            cw_app_rf_qsy_at_row(cy - WF_TOP);
            S->ui_dirty = 1u;
        } else if (x >= DUAL_AF_WF_X) {
            int tap_hz = ((WF_BOT - cy) * 3000) / (WF_H - 1);
            handle_af_tap_hz(tap_hz);
        }
        return;
    }

    /* Bottom TX card */
    if (x >= RIGHT_X && cy >= TX_CARD_Y) {
        if (cy < TX_BOX_Y) {
            uint8_t fid;
            if (x <= 440)      fid = CW_FOC_TX_WPM;
            else if (x <= 550) fid = CW_FOC_TX_TONE;
            else if (x <= 632) fid = CW_FOC_TX_CQ;
            else if (x <= 712) fid = CW_FOC_TX_599;
            else               fid = CW_FOC_TX_73;
            S->focus_id = fid;
            activate_focus_id(fid);
        } else {
            S->focus_id = CW_FOC_TX_BOX;
            activate_focus_id(CW_FOC_TX_BOX);
        }
        return;
    }

    /* Right Decode Cards */
    if (x >= RIGHT_X) {
        int sl = (cy - 2) / CARD_STEP;
        if (sl >= 0 && sl < MAX_SLOTS) {
            uint8_t fid = (uint8_t)(CW_FOC_CH1 + sl);
            S->focus_id = fid;
            activate_focus_id(fid);
        }
    }
}

void cw_ui_draw_frame(struct cw_app *app)
{
    if (!app || !app->k)
        return;

    struct fxp_fb_buf fb;
    if (app->k->gfx.acquire_back(&fb, 1) != 0)
        return;

    struct fxp_surface *dst = &fb.surf;
    struct fxp_radio_state rs;
    struct fxp_time_sync ts;
    struct fxp_datetime dt;
    app->k->radio.get_state(&rs);
    fxp_rt_memset(&ts, 0, sizeof(ts));
    fxp_rt_memset(&dt, 0, sizeof(dt));
    app->k->time.get_utc_sync(&ts);
    fxp_utc_us_to_datetime(&ts, &dt);

    uint8_t tx_st = __atomic_load_n(&app->tx_state, __ATOMIC_ACQUIRE);
    uint8_t hold = __atomic_load_n(&app->hold, __ATOMIC_ACQUIRE);
    ensure_valid_focus(rs.is_tx || tx_st != CW_TX_IDLE);

    draw_topbar(dst, &rs, &dt, tx_st, hold);
    draw_body(dst, &rs, tx_st);
    draw_softbar(dst, tx_st, hold);

    if (app->kb_open)
        draw_keyboard_modal(dst);

    uint32_t now = app->k->time.now_ms();
    if (app->toast_msg[0] && (int32_t)(app->toast_until_ms - now) > 0) {
        app->k->gfx.round_card(dst, 200, 382, 400, 38, 6, FXP_COL_TOPBAR, FXP_COL_TOPBAR, FXP_COL_FOCUS, 1);
        draw_centered_label(dst, 200, 382, 400, 38, app->toast_msg, CW_LABEL_FONT, FXP_COL_FOCUS);
    }

    app->k->gfx.present();
}
