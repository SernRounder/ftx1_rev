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
    return fmt_u32_pad(p, (uint32_t)v, 1);
}

static int in_rect(int x, int y, int rx, int ry, int rw, int rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

static void draw_btn(struct fxp_surface *dst, int x, int y, int w, int h,
                     const char *lbl, uint16_t bg, uint16_t fg, uint16_t border, int active)
{
    K->gfx.round_card(dst, x, y, w, h, 4, bg, bg, active ? FXP_COL_FOCUS : border, active);
    if (lbl && lbl[0]) {
        int tx = x + 8;
        int ty = y + (h - 14) / 2;
        K->gfx.text(dst, tx, ty, lbl, 14u, fg, bg, FXP_GFX_TRANSPARENT);
    }
}

static void draw_stepper(struct fxp_surface *dst, int x, int y, int w, int h,
                         const char *label, const char *val_str)
{
    K->gfx.round_card(dst, x, y, w, h, 4, FXP_COL_PANEL_ALT, FXP_COL_PANEL_ALT, FXP_COL_BORDER, 0);
    K->gfx.text(dst, x + 8, y + 4, label, 11u, FXP_COL_MUTED, FXP_COL_PANEL_ALT, FXP_GFX_TRANSPARENT);
    draw_btn(dst, x + 6, y + 20, 68, h - 26, "  -", FXP_COL_PANEL, FXP_COL_TEXT, FXP_COL_BORDER, 0);
    K->gfx.text(dst, x + w / 2 - 36, y + 25, val_str, 14u, FXP_COL_FOCUS, FXP_COL_PANEL_ALT, FXP_GFX_TRANSPARENT);
    draw_btn(dst, x + w - 74, y + 20, 68, h - 26, "  +", FXP_COL_PANEL, FXP_COL_TEXT, FXP_COL_BORDER, 0);
}

static uint16_t row_fg_color(const struct ft8_rx_row *r)
{
    if (r->has_my) return FXP_COL_RED;
    if (r->is_cq) return r->worked ? FXP_COL_MUTED : FXP_COL_GREEN;
    return r->worked ? FXP_COL_MUTED : FXP_COL_TEXT;
}

static void draw_decode_row(struct fxp_surface *dst, int x, int y, int w, int h,
                            const struct ft8_rx_row *r, int selected)
{
    char line[48];
    char *p = line;
    uint16_t bg = selected ? FXP_RGB565(28, 42, 64) : FXP_COL_PANEL;
    K->gfx.fill_rect(dst, x, y, w, h - 1, bg);
    if (r->is_cq)
        K->gfx.fill_rect(dst, x, y + 2, 3, h - 5, r->worked ? FXP_COL_MUTED : FXP_COL_GREEN);
    else if (r->has_my)
        K->gfx.fill_rect(dst, x, y + 2, 3, h - 5, FXP_COL_RED);

    p = fmt_i32_pad(p, r->snr_db, 1);
    *p++ = ' ';
    p = fmt_u32_pad(p, r->frequency_hz, 4);
    *p++ = ' ';
    size_t rem = sizeof(line) - (size_t)(p - line);
    fxp_rt_strlcpy(p, r->text, rem);
    K->gfx.text(dst, x + 6, y + 4, line, 14u, row_fg_color(r), 0u, FXP_GFX_TRANSPARENT);
}

static void draw_topbar(struct fxp_surface *dst, const struct fxp_radio_state *rs, const struct fxp_datetime *dt)
{
    K->gfx.fill_rect(dst, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H, FXP_COL_TOPBAR);

    const char *pill_txt = rs->is_tx ? "TX" : (S->tx_phase == FT8_TX_ARMED ? "ARM" : "RX");
    uint16_t pill_col = rs->is_tx ? FXP_COL_RED : (S->tx_phase == FT8_TX_ARMED ? FXP_COL_AMBER : FXP_COL_GREEN);
    K->gfx.fill_rect(dst, 8, 6, 44, 24, pill_col);
    K->gfx.text(dst, 16, 11, pill_txt, 14u, FXP_COL_BLACK, 0u, FXP_GFX_TRANSPARENT);

    char fbuf[24];
    uint32_t mhz = (uint32_t)(rs->vfo_a_hz / 1000000ull);
    uint32_t khz = (uint32_t)((rs->vfo_a_hz / 1000ull) % 1000ull);
    uint32_t hz  = (uint32_t)(rs->vfo_a_hz % 1000ull);
    fxp_rt_snprintf(fbuf, sizeof(fbuf), "%u.%03u.%03u", (unsigned)mhz, (unsigned)khz, (unsigned)hz);
    K->gfx.text(dst, 60, 6, fbuf, 24u, FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);

    char blbl[20];
    ft8_app_band_label(rs->vfo_a_hz, blbl, sizeof(blbl));
    K->gfx.text(dst, 266, 11, blbl, 14u, FXP_COL_MUTED, 0u, FXP_GFX_TRANSPARENT);

    for (int i = 0; i < MODE_COUNT; ++i)
        draw_btn(dst, 408 + 56 * i, 5, 52, 26, ft8_modes[i].name,
                 i == S->mode ? FXP_COL_ACCENT : FXP_COL_PANEL_ALT,
                 i == S->mode ? FXP_COL_BLACK : FXP_COL_TEXT, FXP_COL_BORDER, 0);

    const char *status = S->mode == MODE_JS8 ? "NORMAL" : "RX";
    uint16_t b_bg = FXP_COL_PANEL_ALT;
    uint16_t b_fg = FXP_COL_ACCENT;
    if (S->align_state == ALIGN_WAIT) {
        status = "ALIGN";
        b_bg = FXP_COL_AMBER;
        b_fg = FXP_COL_BLACK;
    } else if (S->tx_phase == FT8_TX_SENDING) {
        status = "TX";
        b_bg = FXP_COL_RED;
        b_fg = FXP_COL_BLACK;
    } else if (S->tx_phase == FT8_TX_ARMED) {
        status = "ARM";
        b_bg = FXP_COL_AMBER;
        b_fg = FXP_COL_BLACK;
    }
    K->gfx.fill_rect(dst, 578, 6, 110, 24, b_bg);
    K->gfx.text(dst, 588, 11, status, 14u, b_fg, 0u, FXP_GFX_TRANSPARENT);

    char clk[16];
    fxp_rt_snprintf(clk, sizeof(clk), "%02u:%02u:%02uZ", (unsigned)dt->hour, (unsigned)dt->min, (unsigned)dt->sec);
    K->gfx.text(dst, 706, 11, clk, 14u, FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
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
        K->gfx.text(dst, bx + 12, FXP_SOFTBAR_Y + 17, lbl[i], 14u, fg[i], bg[i], FXP_GFX_TRANSPARENT);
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

    /* Left metadata column (0..44) */
    K->gfx.fill_rect(dst, 0, oy, FT8_LEFT_COL_W, FT8_ZONE_A_H, FXP_COL_PANEL);
    char tbuf[12];
    char *tp = fmt_u32_pad(tbuf, dt->hour, 2);
    *tp++ = ':';
    fmt_u32_pad(tp, dt->min, 2);
    K->gfx.text(dst, 4, oy + 8, tbuf, 12u, FXP_COL_FOCUS, 0u, FXP_GFX_TRANSPARENT);

    K->gfx.text(dst, 4, oy + 24, slot_label(S->slot_parity), 12u, FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
    int pbar = S->slot_elapsed_ms * (FT8_LEFT_COL_W - 8u) / ft8_modes[S->mode].period_ms;
    K->gfx.fill_rect(dst, 4, oy + 42, FT8_LEFT_COL_W - 8, 6, FXP_COL_PANEL_ALT);
    K->gfx.fill_rect(dst, 4, oy + 42, pbar, 6, (S->tx_phase == FT8_TX_SENDING) ? FXP_COL_RED : FXP_COL_ACCENT);

    char fbuf[8];
    unsigned tx_hz = ft8_app_tx_offset_hz();
    fmt_u32_pad(fbuf, tx_hz, 1);
    K->gfx.text(dst, 4, oy + 58, "TX", 11u, FXP_COL_RED, 0u, FXP_GFX_TRANSPARENT);
    K->gfx.text(dst, 4, oy + 72, fbuf, 11u, FXP_COL_RED, 0u, FXP_GFX_TRANSPARENT);

    /* Spectrum overlay & waterfall protected briefly by state_sem */
    K->gfx.fill_rect(dst, FT8_WF_X, oy, FT8_WF_W, FT8_SPEC_H, FXP_COL_BG);
    if (S->state_sem > 0)
        K->rtos.sem_wait(S->state_sem, FXP_WAIT_FOREVER);

    float prev_x = (float)FT8_WF_X, prev_y = (float)(oy + FT8_SPEC_H - 2);
    for (int i = 0; i < FT8_WF_W; i += 2) {
        int b = (i * (FT8_NUM_BINS - 1)) / (FT8_WF_W - 1);
        float v = S->spec_live[b];
        float py = (float)(oy + FT8_SPEC_H - 2) - (v * (float)(FT8_SPEC_H - 5)) * 0.01f;
        if (py < (float)(oy + 2)) py = (float)(oy + 2);
        float px = (float)(FT8_WF_X + i);
        if (i > 0)
            K->gfx.aa_line(dst, prev_x, prev_y, px, py, FXP_COL_ACCENT, 255u);
        prev_x = px;
        prev_y = py;
    }

    if (S->wf_vis) {
        uint16_t *px_base = (uint16_t *)dst->pixels;
        for (int r = 0; r < FT8_WF_H; ++r) {
            uint32_t ring_idx = (S->wf_vis_head + FT8_WF_VIS_ROWS - 1u - (uint32_t)r) % FT8_WF_VIS_ROWS;
            const uint8_t *src_row = S->wf_vis + ring_idx * FT8_WF_VIS_BINS;
            uint16_t *dst_row = px_base + (size_t)(oy + FT8_WF_Y + r) * dst->stride_px + FT8_WF_X;
            K->dsp.lut_blit_i8_to_565(src_row, dst_row, S->wf_lut, FT8_WF_VIS_BINS, FT8_WF_W);
        }
    }
    if (S->state_sem > 0)
        K->rtos.sem_signal(S->state_sem);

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
    fxp_rt_snprintf(bnr, sizeof(bnr), "%s  |  %s:%u  %s:%u  %s%s",
                    S->cfg.view_mode ? "WIDE" : "SPLIT",
                    slot_label(0),
                    (unsigned)S->slot_total[0], slot_label(1), (unsigned)S->slot_total[1],
                    S->dx_call[0] ? "DX:" : "", S->dx_call[0] ? S->dx_call : "");
    K->gfx.text(dst, 8, oy + FT8_ZONE_B_Y + 4, bnr, 14u, FXP_COL_FOCUS, 0u, FXP_GFX_TRANSPARENT);

    /* Zone C decoded message panels (y=166..371) */
    if (S->cfg.view_mode == 0u) {
        int col_w = 396;
        int row_h = FT8_ZONE_C_H / FT8_SPLIT_ROWS;
        K->gfx.line(dst, 400, oy + FT8_ZONE_C_Y, 400, oy + FT8_CANVAS_H - 1, FXP_COL_BORDER);
        for (int col = 0; col < 2; ++col) {
            int start = (int)S->slot_page[col] * FT8_SPLIT_ROWS;
            int bx = (col == 0) ? 2 : 402;
            for (int i = 0; i < FT8_SPLIT_ROWS; ++i) {
                int idx = start + i;
                if (idx >= (int)S->slot_total[col])
                    break;
                draw_decode_row(dst, bx, oy + FT8_ZONE_C_Y + i * row_h, col_w, row_h,
                                &S->slot_rows[col][idx], (S->focus_row == (col * 32 + idx)));
            }
        }
    } else {
        int row_h = FT8_ZONE_C_H / FT8_WIDE_ROWS;
        int start = (int)S->wide_page * FT8_WIDE_ROWS;
        for (int i = 0; i < FT8_WIDE_ROWS; ++i) {
            int idx = start + i;
            if (idx >= (int)S->wide_count)
                break;
            draw_decode_row(dst, 4, oy + FT8_ZONE_C_Y + i * row_h, FT8_CANVAS_W - 8, row_h,
                            &S->wide_rows[idx], (S->focus_row == idx));
        }
    }

    /* Bottom status + quick buttons strip (y=374..428) */
    int by = 374, bh = 54;
    K->gfx.round_card(dst, 4, by, 432, bh, 4, FXP_COL_PANEL, FXP_COL_PANEL, FXP_COL_BORDER, 0);
    char l1[64], l2[64];
    const char *st_pfx = (S->tx_phase == FT8_TX_SENDING) ? "TX: "
                       : (S->tx_phase == FT8_TX_ARMED ? "ARM: " : "RX: ");
    fxp_rt_snprintf(l1, sizeof(l1), "%s%s", st_pfx, S->tx_text[0] ? S->tx_text : S->cfg.my_call);
    fxp_rt_snprintf(l2, sizeof(l2), "DX:%s | RX:%u TX:%u",
                    S->dx_call[0] ? S->dx_call : "---",
                    (unsigned)S->rx_offset_hz, tx_hz);
    K->gfx.text(dst, 10, by + 6,  l1, 14u, FXP_COL_FOCUS, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
    K->gfx.text(dst, 10, by + 29, l2, 14u, FXP_COL_TEXT,  FXP_COL_PANEL, FXP_GFX_TRANSPARENT);

    draw_btn(dst, 442, by, 86, bh, slot_label(S->cfg.tx_slot),
             FXP_COL_PANEL_ALT, FXP_COL_ACCENT, FXP_COL_BORDER, 0);
    draw_btn(dst, 532, by, 86, bh, S->cfg.tx_hold ? "TX LOCK" : "TX HOLD",
             FXP_COL_PANEL_ALT, FXP_COL_TEXT, FXP_COL_BORDER, S->cfg.tx_hold);
    static const char *const sort_lbl[3] = { "RARE", "SORT dB", "SORT km" };
    draw_btn(dst, 622, by, 82, bh, sort_lbl[S->cfg.sort_mode % 3u],
             FXP_COL_PANEL_ALT, FXP_COL_TEXT, FXP_COL_BORDER, 0);
    draw_btn(dst, 708, by, 88, bh, "PAGE >",
             FXP_COL_ACCENT, FXP_COL_BLACK, FXP_COL_BORDER, 0);
}

static void draw_page_tx(struct fxp_surface *dst, const struct fxp_radio_state *rs)
{
    K->gfx.round_card(dst, 12, 44, 452, 380, 6, FXP_COL_PANEL, FXP_COL_PANEL, FXP_COL_BORDER, 0);
    K->gfx.text(dst, 24, 52, "TX MESSAGES", 14u, FXP_COL_ACCENT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);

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
    K->gfx.text(dst, 488, 52, "AUTO QSO & FULL AUTO", 14u, FXP_COL_ACCENT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);

    draw_btn(dst, 486, 78, 292, 42, S->cfg.auto_qso ? "AUTO QSO: ON" : "AUTO QSO: OFF",
             S->cfg.auto_qso ? FXP_COL_GREEN : FXP_COL_PANEL_ALT,
             S->cfg.auto_qso ? FXP_COL_BLACK : FXP_COL_TEXT, FXP_COL_BORDER, 0);
    draw_btn(dst, 486, 128, 292, 42, S->full_enabled ? "STOP FULL AUTO" : "START FULL AUTO",
             FXP_COL_AMBER, FXP_COL_BLACK, FXP_COL_BORDER, S->full_enabled);

    char m1[16], m2[16], m3[16];
    fxp_rt_snprintf(m1, sizeof(m1), "QSO:%u", (unsigned)S->full_done);
    fxp_rt_snprintf(m2, sizeof(m2), "CQ:%d", (int)S->cfg.cq_rounds);
    fxp_rt_snprintf(m3, sizeof(m3), "%u.%uW", (unsigned)(rs->tx_power_deciwatts / 10u),
                    (unsigned)(rs->tx_power_deciwatts % 10u));
    draw_btn(dst, 486, 178, 92, 52, m1, FXP_COL_PANEL_ALT, FXP_COL_GREEN, FXP_COL_BORDER, 0);
    draw_btn(dst, 584, 178, 96, 52, m2, FXP_COL_PANEL_ALT, FXP_COL_FOCUS, FXP_COL_BORDER, 0);
    draw_btn(dst, 686, 178, 92, 52, m3, FXP_COL_PANEL_ALT, FXP_COL_ACCENT, FXP_COL_BORDER, 0);

    K->gfx.round_card(dst, 486, 238, 292, 174, 4, FXP_COL_PANEL_ALT, FXP_COL_PANEL_ALT, FXP_COL_BORDER, 0);
    K->gfx.text(dst, 496, 246, "FULL AUTO QUEUE", 12u, FXP_COL_MUTED, FXP_COL_PANEL_ALT, FXP_GFX_TRANSPARENT);
    for (int i = 0; i < (int)S->full_count && i < 5; ++i) {
        char qline[32];
        fxp_rt_snprintf(qline, sizeof(qline), "%s  %d dB  %u Hz",
                        S->full_queue[i].call, (int)S->full_queue[i].db, (unsigned)S->full_queue[i].hz);
        K->gfx.text(dst, 496, 268 + i * 26, qline, 14u, FXP_COL_TEXT, FXP_COL_PANEL_ALT, FXP_GFX_TRANSPARENT);
    }
}

static void draw_page_bands(struct fxp_surface *dst, const struct fxp_radio_state *rs)
{
    K->gfx.round_card(dst, 12, 44, 384, 380, 6, FXP_COL_PANEL, FXP_COL_PANEL, FXP_COL_BORDER, 0);
    K->gfx.text(dst, 24, 52, "WORKING FREQUENCIES", 14u, FXP_COL_ACCENT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);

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
    K->gfx.text(dst, 420, 52, "CLOCK & SLOT SYNC", 14u, FXP_COL_ACCENT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);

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
}

static void draw_page_setup(struct fxp_surface *dst)
{
    K->gfx.round_card(dst, 12, 44, 384, 380, 6, FXP_COL_PANEL, FXP_COL_PANEL, FXP_COL_BORDER, 0);
    K->gfx.text(dst, 24, 52, "STATION & AUTOMATION", 14u, FXP_COL_ACCENT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);

    char b1[24], b2[24], b3[24], b4[24];
    fxp_rt_snprintf(b1, sizeof(b1), "CALL: %s", S->cfg.my_call);
    fxp_rt_snprintf(b2, sizeof(b2), "GRID: %s", S->cfg.my_grid);
    draw_btn(dst, 24, 76, 174, 52, b1, FXP_COL_PANEL_ALT, FXP_COL_FOCUS, FXP_COL_BORDER, 0);
    draw_btn(dst, 210, 76, 174, 52, b2, FXP_COL_PANEL_ALT, FXP_COL_FOCUS, FXP_COL_BORDER, 0);

    fxp_rt_snprintf(b3, sizeof(b3), "%u", (unsigned)S->cfg.retries);
    fxp_rt_snprintf(b4, sizeof(b4), "%d", (int)S->cfg.cq_rounds);
    draw_stepper(dst, 24,  136, 174, 56, "QSO RETRIES", b3);
    draw_stepper(dst, 210, 136, 174, 56, "CQ ROUNDS",   b4);

    draw_btn(dst, 24, 200, 360, 52,
             S->cfg.tap_mode == 0u ? "ROW TAP: 1-TAP AUTO" : "ROW TAP: SELECT ONLY",
             FXP_COL_PANEL_ALT, FXP_COL_TEXT, FXP_COL_BORDER, 0);
    draw_btn(dst, 24, 260, 360, 52,
             S->cfg.view_mode == 0u ? "VIEW: SPLIT BY SLOT" : "VIEW: WIDE STREAM",
             FXP_COL_PANEL_ALT, FXP_COL_TEXT, FXP_COL_BORDER, 0);
    draw_btn(dst, 24, 320, 360, 48,
             S->cfg.end_with_rr73 ? "FULL AUTO END: RR73" : "FULL AUTO END: RRR",
             S->cfg.end_with_rr73 ? FXP_COL_GREEN : FXP_COL_PANEL_ALT,
             S->cfg.end_with_rr73 ? FXP_COL_BLACK : FXP_COL_TEXT, FXP_COL_BORDER, 0);

    K->gfx.round_card(dst, 408, 44, 380, 380, 6, FXP_COL_PANEL, FXP_COL_PANEL, FXP_COL_BORDER, 0);
    K->gfx.text(dst, 420, 52, "ADIF LOG (FXP_LOG.ADI)", 14u, FXP_COL_ACCENT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
    char lstat[32];
    fxp_rt_snprintf(lstat, sizeof(lstat), "%u QSOs", (unsigned)S->total_logged);
    K->gfx.text(dst, 420, 74, lstat, 14u, FXP_COL_AMBER, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);

    for (uint8_t i = 0u; i < S->recent_count && i < 10u; ++i) {
        const struct fxp_qso_record *q = &S->recent_qsos[i];
        char bl[16], row[48];
        ft8_app_band_label(q->freq_hz, bl, sizeof(bl));
        fxp_rt_snprintf(row, sizeof(row), "%-10s %-4s %s", q->callsign, q->grid[0] ? q->grid : "----", bl);
        draw_btn(dst, 420, 102 + (int)i * 31, 356, 28, row,
                 FXP_COL_PANEL_ALT, FXP_COL_TEXT, FXP_COL_BORDER, 0);
    }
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

    K->gfx.text(dst, 56, 140, S->kb_title, 14u, FXP_COL_ACCENT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
    K->gfx.round_card(dst, 56, 162, 688, 36, 4, FXP_COL_BLACK, FXP_COL_BLACK, FXP_COL_BORDER, 0);
    char disp[JS8_TEXT_CHARS + 1];
    fxp_rt_snprintf(disp, sizeof(disp), "%s_", S->kb_buf);
    K->gfx.text(dst, 66, 172, disp, 14u, FXP_COL_FOCUS, FXP_COL_BLACK, FXP_GFX_TRANSPARENT);

    for (int r = 0; r < 4; ++r) {
        int ky = 206 + r * 44;
        for (int c = 0; c < 10; ++c) {
            char ch_s[2] = { KB_ROWS[r][c], '\0' };
            int kx = 56 + c * 69;
            draw_btn(dst, kx, ky, 64, 38, ch_s, FXP_COL_PANEL_ALT, FXP_COL_TEXT, FXP_COL_BORDER, 0);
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
    } else if (S->kb_target == KB_MY_GRID) {
        fxp_rt_strlcpy(S->cfg.my_grid, S->kb_buf, sizeof(S->cfg.my_grid));
        ft8_app_save_cfg(0);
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
    for (int y = 158; *text; y += 24) {
        char line[65];
        fxp_rt_strlcpy(line, text, sizeof(line));
        K->gfx.text(dst, 56, y, line, 14u, FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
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
    else if (app->js8_detail[0])
        draw_js8_detail(dst);

    uint32_t now = app->k->time.now_ms();
    if (app->toast_msg[0] && (int32_t)(app->toast_until_ms - now) > 0) {
        app->k->gfx.round_card(dst, 200, 382, 400, 38, 6, FXP_COL_TOPBAR, FXP_COL_TOPBAR, FXP_COL_FOCUS, 1);
        app->k->gfx.text(dst, 224, 394, app->toast_msg, 14u, FXP_COL_FOCUS, FXP_COL_TOPBAR, FXP_GFX_TRANSPARENT);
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
        else if (slot == 3) { K->radio.set_mode(0u, FXP_MODE_DATA_U); K->radio.set_filter_hz(3000u); }
        else if (slot == 4) ft8_app_save_cfg(1);
    } else if (S->cur_page == PAGE_SETUP) {
        if (slot == 1)      ft8_app_save_cfg(1);
        else if (slot == 2) { ft8_log_refresh_recent(); ft8_app_toast("LOG RELOADED", 1000u); }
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
            int row_h = FT8_ZONE_C_H / FT8_SPLIT_ROWS;
            int r = (cy - FT8_ZONE_C_Y) / row_h;
            int idx = (int)S->slot_page[col] * FT8_SPLIT_ROWS + r;
            if (idx >= 0 && idx < (int)S->slot_total[col]) {
                S->focus_row = (int8_t)(col * 32 + idx);
                ft8_app_on_row_select(&S->slot_rows[col][idx], S->cfg.tap_mode == 0u);
                S->ui_dirty = 1u;
            }
        } else {
            int row_h = FT8_ZONE_C_H / FT8_WIDE_ROWS;
            int r = (cy - FT8_ZONE_C_Y) / row_h;
            int idx = (int)S->wide_page * FT8_WIDE_ROWS + r;
            if (idx >= 0 && idx < (int)S->wide_count) {
                S->focus_row = (int8_t)idx;
                ft8_app_on_row_select(&S->wide_rows[idx], S->cfg.tap_mode == 0u);
                S->ui_dirty = 1u;
            }
        }
        return;
    }
    if (y >= 374 && y < 428) {
        if (in_rect(x, y, 442, 374, 86, 54))       ft8_app_toggle_tx_slot();
        else if (in_rect(x, y, 532, 374, 86, 54))  { S->cfg.tx_hold ^= 1u; S->ui_dirty = 1u; }
        else if (in_rect(x, y, 622, 374, 82, 54))  { S->cfg.sort_mode = (uint8_t)((S->cfg.sort_mode + 1u) % 3u); S->ui_dirty = 1u; }
        else if (in_rect(x, y, 708, 374, 88, 54))  ft8_app_cycle_page_list(-1);
        K->input.beep(1u);
    }
}

void ft8_ui_handle_touch(uint8_t act, int x, int y)
{
    if (!K || !S || act != FXP_TOUCH_UP)
        return;

    if (S->tx_phase != FT8_TX_IDLE && y >= FXP_SOFTBAR_Y && x / (FXP_SCREEN_W / 6) == 5) {
        handle_softbar_touch(5);
        return;
    }
    if (S->kb_target != KB_NONE) {
        handle_kb_touch(x, y);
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
            K->input.beep(1u);
            S->ui_dirty = 1u;
        } else if (in_rect(x, y, 380, 372, 68, 36)) {
            int hz = (int)S->cfg.tx_offset_hz + 50;
            if (hz > FT8_TX_MAX_HZ) hz = FT8_TX_MAX_HZ;
            S->cfg.tx_offset_hz = (uint16_t)hz;
            K->input.beep(1u);
            S->ui_dirty = 1u;
        } else if (S->mode != MODE_JS8 && in_rect(x, y, 486, 78, 292, 42)) {
            S->cfg.auto_qso ^= 1u;
            K->input.beep(1u);
            S->ui_dirty = 1u;
        } else if (S->mode != MODE_JS8 && in_rect(x, y, 486, 128, 292, 42)) {
            S->full_enabled ^= 1u;
            K->input.beep(1u);
            S->ui_dirty = 1u;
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
            K->input.beep(1u);
            S->ui_dirty = 1u;
        } else if (in_rect(x, y, 702, 280, 68, 30)) {
            int tz = (int)S->cfg.utc_tz_min + 30;
            if (tz > 840) tz = 840;
            S->cfg.utc_tz_min = (int16_t)tz;
            K->input.beep(1u);
            S->ui_dirty = 1u;
        } else if (in_rect(x, y, 420, 328, 356, 44)) {
            ft8_app_reset_offset();
            K->input.beep(1u);
        }
    } else if (S->cur_page == PAGE_SETUP) {
        if (in_rect(x, y, 24, 76, 174, 52)) {
            ft8_ui_open_kb(KB_MY_CALL, "MY CALL", S->cfg.my_call, 12u);
            K->input.beep(1u);
        } else if (in_rect(x, y, 210, 76, 174, 52)) {
            ft8_ui_open_kb(KB_MY_GRID, "MY GRID", S->cfg.my_grid, 6u);
            K->input.beep(1u);
        } else if (in_rect(x, y, 30, 156, 68, 30)) {
            if (S->cfg.retries > 0u) S->cfg.retries--;
            K->input.beep(1u); S->ui_dirty = 1u;
        } else if (in_rect(x, y, 124, 156, 68, 30)) {
            if (S->cfg.retries < 20u) S->cfg.retries++;
            K->input.beep(1u); S->ui_dirty = 1u;
        } else if (in_rect(x, y, 216, 156, 68, 30)) {
            if (S->cfg.cq_rounds > -1) S->cfg.cq_rounds--;
            K->input.beep(1u); S->ui_dirty = 1u;
        } else if (in_rect(x, y, 310, 156, 68, 30)) {
            if (S->cfg.cq_rounds < 20) S->cfg.cq_rounds++;
            K->input.beep(1u); S->ui_dirty = 1u;
        } else if (in_rect(x, y, 24, 200, 360, 52)) {
            S->cfg.tap_mode ^= 1u; K->input.beep(1u); S->ui_dirty = 1u;
        } else if (in_rect(x, y, 24, 260, 360, 52)) {
            ft8_app_toggle_view_mode(); K->input.beep(1u);
        } else if (in_rect(x, y, 24, 320, 360, 48)) {
            S->cfg.end_with_rr73 ^= 1u; K->input.beep(1u); S->ui_dirty = 1u;
        } else if (x >= 420 && y >= 102) {
            int idx = (y - 102) / 31;
            if (idx >= 0 && idx < (int)S->recent_count && idx < 10) {
                fxp_rt_strlcpy(S->dx_call, S->recent_qsos[idx].callsign, sizeof(S->dx_call));
                K->input.beep(1u);
                S->ui_dirty = 1u;
            }
        }
    }
}
