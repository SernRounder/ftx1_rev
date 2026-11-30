#include "cw_app.h"

static const uint16_t SLOT_COLORS[MAX_SLOTS] = {
    FXP_RGB565(255, 184, 32),
    FXP_RGB565(48, 212, 255),
    FXP_RGB565(72, 232, 132),
    FXP_RGB565(236, 118, 224),
};

static const char *const GAIN_LABELS[4] = { "AUTO", "+6dB", "+12d", "-6dB" };

static const char *const MODE_NAMES[12] = {
    "LSB", "USB", "CW-L", "CW-U", "AM", "AM-N",
    "FM", "FM-N", "DATA-L", "DATA-U", "C4FM", "D-FM"
};

static int in_rect(int x, int y, int rx, int ry, int rw, int rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

static int hz_to_y(int hz)
{
    if (hz < 0) hz = 0;
    if (hz > 3000) hz = 3000;
    return CW_BODY_Y + WF_BOT - (hz * (WF_H - 1)) / 3000;
}

static void draw_btn(struct fxp_surface *dst, int x, int y, int w, int h,
                     const char *lbl, uint16_t bg, uint16_t fg, uint16_t border, int active)
{
    K->gfx.round_card(dst, x, y, w, h, 4, bg, bg, active ? FXP_COL_FOCUS : border, active);
    if (lbl && lbl[0]) {
        int len = (int)fxp_rt_strlen(lbl);
        int tw = len * 8;
        int tx = (tw + 8 < w) ? (x + (w - tw) / 2) : (x + 6);
        int ty = y + (h - 14) / 2;
        K->gfx.text(dst, tx, ty, lbl, 14u, fg, bg, FXP_GFX_TRANSPARENT);
    }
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

static void draw_topbar(struct fxp_surface *dst, const struct fxp_radio_state *rs,
                        const struct fxp_datetime *dt, uint8_t tx_st, uint8_t hold)
{
    K->gfx.fill_rect(dst, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H, FXP_COL_TOPBAR);

    int is_tx = (rs->is_tx || tx_st != CW_TX_IDLE);
    K->gfx.fill_rect(dst, 8, 6, 44, 24, is_tx ? FXP_COL_RED : FXP_COL_GREEN);
    K->gfx.text(dst, 18, 11, is_tx ? "TX" : "RX", 14u, FXP_COL_BLACK, 0u, FXP_GFX_TRANSPARENT);

    uint64_t vfo = rs->active_vfo ? rs->vfo_b_hz : rs->vfo_a_hz;
    char fbuf[24];
    uint32_t mhz = (uint32_t)(vfo / 1000000ull);
    uint32_t khz = (uint32_t)((vfo / 1000ull) % 1000ull);
    uint32_t hz  = (uint32_t)(vfo % 1000ull);
    fxp_rt_snprintf(fbuf, sizeof(fbuf), "%u.%03u.%03u", (unsigned)mhz, (unsigned)khz, (unsigned)hz);
    K->gfx.text(dst, 60, 6, fbuf, 24u, FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);

    const char *mname = (rs->mode < 12u) ? MODE_NAMES[rs->mode] : "USB";
    char mbuf[24];
    uint16_t pitch = rs->cw_pitch_hz ? rs->cw_pitch_hz : 700u;
    fxp_rt_snprintf(mbuf, sizeof(mbuf), "%s %uHz", mname, (unsigned)pitch);
    K->gfx.text(dst, 260, 11, mbuf, 14u, FXP_COL_MUTED, 0u, FXP_GFX_TRANSPARENT);

    K->gfx.text(dst, 424, 11, "CW SKIMMER", 14u, FXP_COL_ACCENT, 0u, FXP_GFX_TRANSPARENT);

    const char *b_txt = "CW RX";
    uint16_t b_bg = FXP_COL_PANEL_ALT;
    uint16_t b_fg = FXP_COL_ACCENT;
    if (tx_st == CW_TX_HW_CW) {
        b_txt = "HW CW TX";
        b_bg = FXP_COL_RED;
        b_fg = FXP_COL_BLACK;
    } else if (tx_st == CW_TX_STREAM || tx_st == CW_TX_DRAINING) {
        b_txt = "AF CW TX";
        b_bg = FXP_COL_RED;
        b_fg = FXP_COL_BLACK;
    } else if (hold) {
        b_txt = "HOLD";
        b_bg = FXP_COL_AMBER;
        b_fg = FXP_COL_BLACK;
    }
    K->gfx.fill_rect(dst, 578, 6, 110, 24, b_bg);
    K->gfx.text(dst, 588, 11, b_txt, 14u, b_fg, 0u, FXP_GFX_TRANSPARENT);

    char clk[16];
    fxp_rt_snprintf(clk, sizeof(clk), "%02u:%02u:%02uZ",
                    (unsigned)dt->hour, (unsigned)dt->min, (unsigned)dt->sec);
    K->gfx.text(dst, 706, 11, clk, 14u, FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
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
        draw_btn(dst, bx, FXP_SOFTBAR_Y + 5, bw, FXP_SOFTBAR_H - 10, lbl[i], bg[i], fg[i], FXP_COL_BORDER,
                 (i == 4 && is_tx) || (i == 2 && hold));
    }
}

static void draw_body(struct fxp_surface *dst, uint8_t tx_st)
{
    const int by0 = CW_BODY_Y;
    const int wf_top_y = by0 + WF_TOP;
    const int wf_bot_y = by0 + WF_BOT;

    K->gfx.fill_rect(dst, 0, by0, FXP_SCREEN_W, CW_BODY_H, FXP_COL_BG);

    /* Left header: title + AF meter + Gain pill */
    K->gfx.fill_rect(dst, 0, by0, DIV_X, WF_TOP, FXP_RGB565(16, 24, 38));
    K->gfx.text(dst, 5, by0 + 4, "CW FFT 0-3k", 14u, FXP_COL_ACCENT, 0u, FXP_GFX_TRANSPARENT);
    K->gfx.rect(dst, 99, by0 + 4, 166, 13, FXP_COL_BORDER);
    uint8_t af_px = __atomic_load_n(&S->af_smooth_px, __ATOMIC_RELAXED);
    if (af_px)
        K->gfx.fill_rect(dst, 102, by0 + 7, af_px, 7, af_px < 104 ? FXP_COL_GREEN : FXP_COL_AMBER);
    if (S->af_peak_px >= 2u)
        K->gfx.fill_rect(dst, 101 + S->af_peak_px, by0 + 6, 2, 9, FXP_COL_TEXT);
    K->gfx.pill(dst, 270, by0 + 2, 46, 17, GAIN_LABELS[S->gain_mode & 3u], FXP_COL_ACCENT, 0);

    /* Frequency axis */
    K->gfx.fill_rect(dst, 0, wf_top_y, AXIS_W, CW_BODY_H - WF_TOP, FXP_COL_BLACK);
    K->gfx.fill_rect(dst, WF_X, wf_bot_y + 1, DIV_X - WF_X, CW_BODY_H - (WF_BOT + 1), FXP_COL_BLACK);
    static const char *const tick_lbl[4] = { "0", "1k", "2k", "3k" };
    for (int i = 0; i < 4; ++i) {
        int ty = hz_to_y(i * 1000);
        K->gfx.fill_rect(dst, AXIS_W - 6, ty, 6, 1, FXP_COL_MUTED);
        int ly = ty - 7;
        if (ly < wf_top_y) ly = wf_top_y;
        if (ly > by0 + CW_BODY_H - 14) ly = by0 + CW_BODY_H - 14;
        K->gfx.text(dst, 2, ly, tick_lbl[i], 14u, FXP_COL_MUTED, 0u, FXP_GFX_TRANSPARENT);
    }

    if (S->state_sem > 0)
        K->rtos.sem_wait(S->state_sem, FXP_WAIT_FOREVER);

    /* Waterfall blit */
    uint16_t *fb = (uint16_t *)dst->pixels;
    for (int row = 0; row < WF_H; ++row) {
        unsigned b0 = S->bin_lo[row];
        unsigned b1 = S->bin_hi[row];
        unsigned fr = S->bin_fr_q8[row];
        unsigned inv = 256u - fr;
        uint16_t *dst_row = fb + (size_t)(wf_top_y + row) * dst->stride_px + WF_X;
        for (int col = 0; col < WF_W; ++col) {
            const uint8_t *rcol = S->wf_ring + (size_t)((S->wf_head + (uint32_t)col) % WF_W) * WF_BINS;
            unsigned v = ((unsigned)rcol[b0] * inv + (unsigned)rcol[b1] * fr + 128u) >> 8;
            dst_row[col] = S->wf_lut[v > 255u ? 255u : v];
        }
    }

    /* Live spectrum bar */
    K->gfx.fill_rect(dst, SPEC_X, wf_top_y, SPEC_W, WF_H, FXP_COL_BLACK);
    int plx = SPEC_X + 1;
    for (int row = 0; row < WF_H; ++row) {
        int clx = SPEC_X + 1 + ((int)S->spec_live[S->bin_lo[row]] * (SPEC_W - 4)) / 255;
        int py = wf_top_y + row;
        if (clx > SPEC_X + 1)
            K->gfx.fill_rect(dst, SPEC_X + 1, py, clx - SPEC_X - 1, 1, FXP_RGB565(18, 68, 96));
        if (row > 0)
            K->gfx.line(dst, plx, py - 1, clx, py, FXP_COL_ACCENT);
        plx = clx;
    }

    /* Pitch, selected slot, and TX cursors */
    if (S->last_pitch_hz >= 200u && S->last_pitch_hz <= 3000u)
        K->gfx.blend_rect(dst, WF_X, hz_to_y((int)S->last_pitch_hz) - 2, WF_W, 5, FXP_COL_ACCENT, 90u);
    if (S->slots[S->selected_slot].active) {
        int sy = hz_to_y((int)S->slots[S->selected_slot].hz);
        K->gfx.line(dst, WF_X, sy, WF_X + WF_W - 1, sy, SLOT_COLORS[S->selected_slot]);
    }
    int txy = hz_to_y((int)cw_app_current_tx_hz());
    K->gfx.line(dst, WF_X, txy, SPEC_X + SPEC_W - 1, txy, FXP_COL_RED);

    K->gfx.rect(dst, WF_X, wf_top_y, WF_W, WF_H, FXP_COL_BORDER);
    K->gfx.rect(dst, SPEC_X, wf_top_y, SPEC_W, WF_H, FXP_COL_BORDER);

    /* Gutter markers */
    K->gfx.fill_rect(dst, GUTTER_X, wf_top_y, GUTTER_W, WF_H, FXP_RGB565(10, 14, 24));
    for (int i = 0; i < MAX_SLOTS; ++i) {
        const struct cw_ui_slot *sl = &S->slots[i];
        if (!sl->active)
            continue;
        int sy = hz_to_y((int)sl->hz);
        int my = sy - 9;
        if (my < wf_top_y + 2) my = wf_top_y + 2;
        if (my > wf_bot_y - 18) my = wf_bot_y - 18;
        int is_sel = ((uint8_t)i == S->selected_slot);
        K->gfx.line(dst, GUTTER_X, sy, GUTTER_X + 10, my + 9, SLOT_COLORS[i]);
        K->gfx.round_card(dst, GUTTER_X + 10, my, 24, 18, 4,
                          is_sel ? SLOT_COLORS[i] : FXP_RGB565(20, 30, 48),
                          FXP_COL_BLACK, SLOT_COLORS[i], is_sel);
        char num[2] = { (char)('1' + i), '\0' };
        K->gfx.text(dst, GUTTER_X + 18, my + 2, num, 14u,
                    is_sel ? FXP_COL_BLACK : SLOT_COLORS[i], 0u, FXP_GFX_TRANSPARENT);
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

    if (!any) {
        K->gfx.round_card(dst, CARD_X + 8, by0 + 16, CARD_W - 16, 178, 4,
                          FXP_RGB565(22, 32, 50), FXP_COL_BLACK, FXP_COL_ACCENT, 1);
        K->gfx.text(dst, CARD_X + 24, by0 + 34, "CW SKIMMER V2.0", 20u, FXP_COL_FOCUS, 0u, FXP_GFX_TRANSPARENT);
        K->gfx.text(dst, CARD_X + 24, by0 + 76, "16kHz RX | CW-U/L Key + AF CW TX", 14u,
                    FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
        K->gfx.text(dst, CARD_X + 24, by0 + 104, "TAP WATERFALL TO TUNE OR SELECT CH", 14u,
                    FXP_COL_MUTED, 0u, FXP_GFX_TRANSPARENT);
        K->gfx.text(dst, CARD_X + 24, by0 + 132, "TAP TX BOX BELOW TO ENTER CW TEXT", 14u,
                    FXP_COL_MUTED, 0u, FXP_GFX_TRANSPARENT);
    } else {
        for (int i = 0; i < MAX_SLOTS; ++i) {
            const struct cw_ui_slot *sl = &S->slots[i];
            int cy = by0 + 2 + i * CARD_STEP;
            int is_sel = ((uint8_t)i == S->selected_slot);
            uint16_t accent = SLOT_COLORS[i];
            if (!sl->active) {
                K->gfx.round_card(dst, CARD_X, cy, CARD_W, CARD_H, 4,
                                  FXP_RGB565(14, 20, 32), FXP_COL_BLACK,
                                  is_sel ? FXP_COL_FOCUS : FXP_COL_BORDER, 0);
                continue;
            }
            K->gfx.round_card(dst, CARD_X, cy, CARD_W, CARD_H, 4,
                              is_sel ? FXP_RGB565(28, 42, 64) : FXP_COL_PANEL,
                              FXP_COL_BLACK, is_sel ? FXP_COL_FOCUS : accent, is_sel);
            K->gfx.fill_rect(dst, CARD_X + 4, cy + 6, 3, CARD_H - 12, accent);
            uint8_t alpha = sl->live_key ? 255u : (S->key_glow[i] > 45u ? S->key_glow[i] : 45u);
            K->gfx.aa_dot(dst, (float)(CARD_X + 16), (float)(cy + 9), 3.0f, accent, alpha);

            char hdr[32];
            fxp_rt_snprintf(hdr, sizeof(hdr), "%uHz %uWPM", (unsigned)sl->hz, (unsigned)sl->wpm);
            K->gfx.text(dst, CARD_X + 26, cy + 3, hdr, 14u,
                        is_sel ? FXP_COL_FOCUS : FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
            K->gfx.fill_rect(dst, CARD_X + CARD_W - 64, cy + 6, S->snr_px[i], 5, accent);

            char pfx[3] = { (char)('1' + i), ':', '\0' };
            K->gfx.pill(dst, CARD_X + 12, cy + 20, 36, 22, pfx, accent, 0);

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
                K->gfx.text(dst, CARD_X + 54, cy + 17, l1, 20u, FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
            }

            K->gfx.text(dst, CARD_X + 12, cy + 46, ">", 20u,
                        sl->live_key ? FXP_COL_GREEN : accent, 0u, FXP_GFX_TRANSPARENT);
            unsigned n2 = (sl->text_len > sl->split_pos) ? (unsigned)(sl->text_len - sl->split_pos) : 0u;
            if (n2 > LIVE_COLS)
                n2 = LIVE_COLS;
            if (n2) {
                fxp_rt_memcpy(l2, sl->text + sl->split_pos, n2);
                l2[n2] = '\0';
                K->gfx.text(dst, CARD_X + 32, cy + 46, l2, 20u, FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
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
    K->gfx.text(dst, CARD_X + 14, cy + 5, is_tx ? "TX!" : "TX", 14u, FXP_COL_RED, 0u, FXP_GFX_TRANSPARENT);

    char wl[12], hl[12];
    fxp_rt_snprintf(wl, sizeof(wl), "%uWPM", (unsigned)cw_app_current_tx_wpm());
    fxp_rt_snprintf(hl, sizeof(hl), "%uHz", (unsigned)cw_app_current_tx_hz());
    K->gfx.pill(dst, 374, cy + 2, 64, 19, wl, FXP_COL_ACCENT, 0);
    K->gfx.pill(dst, 444, cy + 2, 104, 19, hl,
                S->cfg.tx_follow_ch ? FXP_COL_FOCUS : FXP_COL_GREEN, S->cfg.tx_follow_ch);
    static const struct { int16_t x, w; const char *lbl; } MP[3] = {
        {556, 74, "CQ"}, {636, 74, "599"}, {716, 74, "73"}
    };
    for (int i = 0; i < 3; ++i)
        K->gfx.pill(dst, MP[i].x, cy + 2, MP[i].w, 19, MP[i].lbl, FXP_COL_TEXT, 0);

    K->gfx.round_card(dst, TX_BOX_X, tbox_y, TX_BOX_W, TX_BOX_H, 4,
                      FXP_RGB565(10, 14, 24), FXP_COL_BLACK,
                      is_tx ? FXP_COL_FOCUS : FXP_COL_BORDER, 0);
    if (!is_tx) {
        size_t len = fxp_rt_strlen(S->cfg.tx_text);
        if (!len) {
            K->gfx.text(dst, TX_BOX_X + 12, tbox_y + 18, "TAP TO ENTER CW TX", 14u,
                        FXP_COL_MUTED, 0u, FXP_GFX_TRANSPARENT);
        } else {
            const char *vis = S->cfg.tx_text + (len > TX_VISIBLE_COLS ? len - TX_VISIBLE_COLS : 0u);
            K->gfx.text(dst, TX_BOX_X + 10, tbox_y + 9, vis, 24u,
                        FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
        }
    } else {
        uint8_t cidx = S->tx_char_idx;
        const char *vis = S->tx_send_buf + (cidx > 16u ? cidx - 10u : 0u);
        K->gfx.text(dst, TX_BOX_X + 10, tbox_y + 9, vis, 24u, FXP_COL_FOCUS, 0u, FXP_GFX_TRANSPARENT);
        uint32_t d16 = (S->tx_done_samples > S->tx_total_samples ? S->tx_total_samples : S->tx_done_samples) >> 4;
        uint32_t t16 = (S->tx_total_samples >> 4) | 1u;
        int fw = (int)((d16 * (TX_BOX_W - 8u)) / t16);
        if (fw > 0)
            K->gfx.fill_rect(dst, TX_BOX_X + 4, tbox_y + TX_BOX_H - 6, fw, 3, FXP_COL_RED);
    }
}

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

    K->gfx.text(dst, 46, 92, "CW TX TEXT (MAX 44)", 14u, FXP_COL_ACCENT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
    K->gfx.round_card(dst, 46, 112, 708, 36, 4, FXP_COL_BLACK, FXP_COL_BLACK, FXP_COL_BORDER, 0);

    size_t len = fxp_rt_strlen(S->kb_buf);
    const char *tail = S->kb_buf + (len > 40u ? len - 40u : 0u);
    char disp[46];
    fxp_rt_snprintf(disp, sizeof(disp), "%s_", tail);
    K->gfx.text(dst, 56, 122, disp, 14u, FXP_COL_FOCUS, FXP_COL_BLACK, FXP_GFX_TRANSPARENT);

    for (int r = 0; r < 4; ++r) {
        int ky = 156 + r * 42;
        for (int c = 0; c < 10; ++c) {
            char ch_s[2] = { KB_ROWS[r][c], '\0' };
            int kx = 46 + c * 71;
            draw_btn(dst, kx, ky, 66, 36, ch_s, FXP_COL_PANEL_ALT, FXP_COL_TEXT, FXP_COL_BORDER, 0);
        }
    }

    int my = 326;
    for (int i = 0; i < 7; ++i) {
        int mx = 46 + i * 102;
        draw_btn(dst, mx, my, 96, 36, KB_MACROS[i], FXP_RGB565(24, 42, 68), FXP_COL_ACCENT, FXP_COL_BORDER, 0);
    }

    int ay = 372;
    draw_btn(dst, 46,  ay, 112, 40, "SPACE",  FXP_COL_PANEL_ALT, FXP_COL_TEXT,  FXP_COL_BORDER, 0);
    draw_btn(dst, 164, ay, 112, 40, "BKSP",   FXP_COL_PANEL_ALT, FXP_COL_AMBER, FXP_COL_BORDER, 0);
    draw_btn(dst, 282, ay, 112, 40, "CLEAR",  FXP_COL_PANEL_ALT, FXP_COL_RED,   FXP_COL_BORDER, 0);
    draw_btn(dst, 400, ay, 112, 40, "CANCEL", FXP_COL_RED,       FXP_COL_TEXT,  FXP_COL_BORDER, 0);
    draw_btn(dst, 518, ay, 114, 40, "OK",     FXP_COL_GREEN,     FXP_COL_BLACK, FXP_COL_BORDER, 0);
    draw_btn(dst, 638, ay, 116, 40, "SEND",   FXP_COL_ACCENT,    FXP_COL_BLACK, FXP_COL_BORDER, 0);
}

void cw_ui_open_kb(void)
{
    if (!S)
        return;
    fxp_rt_strlcpy(S->kb_buf, S->cfg.tx_text, sizeof(S->kb_buf));
    S->kb_open = 1u;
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

static void handle_kb_touch(int x, int y)
{
    for (int r = 0; r < 4; ++r) {
        int ky = 156 + r * 42;
        for (int c = 0; c < 10; ++c) {
            int kx = 46 + c * 71;
            if (in_rect(x, y, kx, ky, 66, 36)) {
                kb_append_char(KB_ROWS[r][c]);
                S->ui_dirty = 1u;
                return;
            }
        }
    }
    for (int i = 0; i < 7; ++i) {
        int mx = 46 + i * 102;
        if (in_rect(x, y, mx, 326, 96, 36)) {
            kb_append_token(KB_MACROS[i]);
            S->ui_dirty = 1u;
            return;
        }
    }
    int ay = 372;
    if (in_rect(x, y, 46, ay, 112, 40)) {
        kb_append_char(' ');
    } else if (in_rect(x, y, 164, ay, 112, 40)) {
        size_t l = fxp_rt_strlen(S->kb_buf);
        if (l > 0u) S->kb_buf[l - 1u] = '\0';
        K->input.beep(1u);
    } else if (in_rect(x, y, 282, ay, 112, 40)) {
        S->kb_buf[0] = '\0';
        K->input.beep(1u);
    } else if (in_rect(x, y, 400, ay, 112, 40)) {
        S->kb_open = 0u;
        K->input.beep(1u);
    } else if (in_rect(x, y, 518, ay, 114, 40)) {
        kb_commit(0);
    } else if (in_rect(x, y, 638, ay, 116, 40)) {
        kb_commit(1);
    }
    S->ui_dirty = 1u;
}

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
        K->input.beep(1u);
        if (slot == 0) {
            if (__atomic_load_n(&S->tx_state, __ATOMIC_ACQUIRE) != CW_TX_IDLE)
                cw_app_abort_tx(1);
            else
                S->running = 0u;
        } else if (slot == 1) {
            cw_app_handle_qsy();
        } else if (slot == 2) {
            cw_app_handle_hold();
        } else if (slot == 3) {
            cw_app_handle_clear();
        } else if (slot == 4) {
            cw_app_handle_send();
        } else if (slot == 5) {
            cw_app_handle_save_txt();
        }
        S->ui_dirty = 1u;
        return;
    }

    int cy = y - CW_BODY_Y;
    if (cy < 0)
        return;

    if (x >= 266 && x <= 318 && cy < WF_TOP) {
        S->gain_mode = (uint8_t)((S->gain_mode + 1u) & 3u);
        K->input.beep(1u);
        S->ui_dirty = 1u;
        return;
    }

    if (x < DIV_X && cy >= WF_TOP && cy <= WF_BOT) {
        int tap_hz = ((WF_BOT - cy) * 3000) / (WF_H - 1);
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
        return;
    }

    if (x >= RIGHT_X && cy >= TX_CARD_Y) {
        if (__atomic_load_n(&S->tx_state, __ATOMIC_ACQUIRE) != CW_TX_IDLE) {
            K->input.beep(3u);
            return;
        }
        if (cy < TX_BOX_Y) {
            K->input.beep(1u);
            if (x <= 440) {
                S->cfg.tx_wpm_idx = (uint8_t)((S->cfg.tx_wpm_idx + 1u) % 6u);
            } else if (x <= 550) {
                S->cfg.tx_follow_ch ^= 1u;
            } else if (x <= 632) {
                cw_app_set_macro_cq();
            } else {
                cw_sanitize_text(S->cfg.tx_text,
                                 x <= 712 ? "UR 599 599 BK" : "TNX 73 TU",
                                 sizeof(S->cfg.tx_text));
            }
        } else {
            K->input.beep(1u);
            cw_ui_open_kb();
        }
        S->ui_dirty = 1u;
        return;
    }

    if (x >= RIGHT_X) {
        int sl = (cy - 2) / CARD_STEP;
        if (sl >= 0 && sl < MAX_SLOTS) {
            S->selected_slot = (uint8_t)sl;
            K->input.beep(1u);
            S->ui_dirty = 1u;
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

    draw_topbar(dst, &rs, &dt, tx_st, hold);
    draw_body(dst, tx_st);
    draw_softbar(dst, tx_st, hold);

    if (app->kb_open)
        draw_keyboard_modal(dst);

    uint32_t now = app->k->time.now_ms();
    if (app->toast_msg[0] && (int32_t)(app->toast_until_ms - now) > 0) {
        app->k->gfx.round_card(dst, 200, 382, 400, 38, 6, FXP_COL_TOPBAR, FXP_COL_TOPBAR, FXP_COL_FOCUS, 1);
        app->k->gfx.text(dst, 224, 394, app->toast_msg, 14u, FXP_COL_FOCUS, FXP_COL_TOPBAR, FXP_GFX_TRANSPARENT);
    }

    app->k->gfx.present();
}
