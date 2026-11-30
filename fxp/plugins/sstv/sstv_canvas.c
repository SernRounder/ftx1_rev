#include "sstv_app.h"

enum {
    IMAGE_X = 8,
    IMAGE_Y = 42,
    IMAGE_W = 448,
    IMAGE_H = 346,
    SIDE_X = 464,
    SIDE_W = SSTV_SCOPE_W,
    KEY_W = 133,
    FILE_Y = 64,
    FILE_ROW_H = 42,
    KBD_X = 28,
    KBD_Y = 148,
    KBD_W = 74,
    KBD_H = 48,
};

static const char KBD_KEYS[] = "1234567890QWERTYUIOPASDFGHJKL-ZXCVBNM/ .";

static void text(struct fxp_surface *dst, int x, int y, const char *str, uint16_t color)
{
    K->gfx.text(dst, x, y, str, 14u, color, FXP_COL_BG, FXP_GFX_TRANSPARENT);
}

static void button(struct fxp_surface *dst, int x, int y, int w, int h,
                   const char *label, uint16_t color)
{
    K->gfx.fill_rect(dst, x, y, w, h, FXP_COL_PANEL);
    K->gfx.rect(dst, x, y, w, h, FXP_COL_BORDER);
    int width = (int)fxp_rt_strlen(label) * 8;
    text(dst, x + (w - width) / 2, y + (h - 14) / 2, label, color);
}

static struct fxp_surface region(const struct fxp_surface *dst, int x, int y, int w, int h)
{
    struct fxp_surface sub = *dst;
    sub.pixels = (uint16_t *)dst->pixels + (size_t)y * dst->stride_px + x;
    sub.width = (uint16_t)w;
    sub.height = (uint16_t)h;
    return sub;
}

static void draw_image(const struct sstv_app *s, struct fxp_surface *dst, int tx,
                       int x, int y, int w, int h)
{
    const uint16_t *pixels = tx ? s->tx_img : s->rx_img;
    int sw = tx ? s->tx_img_w : s->rx_img_w;
    int sh = tx ? s->tx_img_h : s->rx_img_h;
    struct fxp_surface box = region(dst, x, y, w, h);
    K->gfx.fill_rect(&box, 0, 0, w, h, FXP_COL_BLACK);
    if (!pixels) {
        text(&box, 14, 14, tx ? "Select an image in FILES" : "Waiting for an SSTV frame", FXP_COL_MUTED);
        return;
    }

    int dw = w, dh = h;
    if (s->cfg.view_scale == SCALE_1X1) {
        dw = sw;
        dh = sh;
    } else if (s->cfg.view_scale != SCALE_FILL) {
        int aw = s->cfg.view_scale == SCALE_4_3 ? 4 : sw;
        int ah = s->cfg.view_scale == SCALE_4_3 ? 3 : sh;
        if (w * ah <= h * aw)
            dh = w * ah / aw;
        else
            dw = h * aw / ah;
    }
    if (dw == sw && dh == sh)
        K->gfx.blit_rgb565(&box, (w - dw) / 2, (h - dh) / 2, dw, dh, pixels, sw, sh);
    else
        K->gfx.blit_bilinear_rgb565(&box, (w - dw) / 2, (h - dh) / 2, dw, dh, pixels, sw, sh);
}

static int scope_x(unsigned hz)
{
    return (int)((hz - 900u) * (SSTV_SCOPE_W - 1u) / 1700u);
}

static void draw_scope(const struct sstv_scope *sc, struct fxp_surface *dst)
{
    struct fxp_surface box = region(dst, SIDE_X, IMAGE_Y, SSTV_SCOPE_W, SSTV_SCOPE_H);
    K->gfx.fill_rect(&box, 0, 0, SSTV_SCOPE_W, SSTV_SCOPE_H, FXP_COL_PANEL);
    int prev_x = 0;
    int prev_y = SSTV_SCOPE_SPEC_H - 2;
    for (unsigned b = 0; b < SSTV_FFT_BINS; ++b) {
        int x = (int)(b * (SSTV_SCOPE_W - 1u) / (SSTV_FFT_BINS - 1u));
        int y = SSTV_SCOPE_SPEC_H - 2 - (int)(sc->spec_bins[b] * (SSTV_SCOPE_SPEC_H - 5u) / 255u);
        if (b)
            K->gfx.line(&box, prev_x, prev_y, x, y, FXP_COL_ACCENT);
        prev_x = x;
        prev_y = y;
    }

    unsigned rows = sc->frames < SSTV_SCOPE_WF_H ? sc->frames : SSTV_SCOPE_WF_H;
    for (unsigned r = 0; r < rows; ++r) {
        unsigned src = (sc->wf_head + SSTV_SCOPE_WF_H - 1u - r) % SSTV_SCOPE_WF_H;
        uint16_t *d = (uint16_t *)box.pixels + (size_t)(30u + r) * box.stride_px;
        K->dsp.lut_blit_i8_to_565(sc->wf_rows[src], d, sc->wf_lut, SSTV_FFT_BINS, SSTV_SCOPE_W);
    }
    const unsigned tones[] = {1200u, 1500u, 1900u, 2300u};
    const uint16_t colors[] = {FXP_COL_AMBER, FXP_COL_MUTED, FXP_COL_ACCENT, FXP_COL_GREEN};
    for (unsigned i = 0; i < sizeof(tones) / sizeof(tones[0]); ++i) {
        int x = scope_x(tones[i]);
        K->gfx.line(&box, x, 0, x, SSTV_SCOPE_H - 1, colors[i]);
    }
}

static void draw_operate(const struct sstv_app *s, struct fxp_surface *dst)
{
    const int tx = s->tx_phase != SSTV_TX_IDLE;
    char buf[52];
    if (tx) {
        K->gfx.fill_rect(dst, IMAGE_X, IMAGE_Y, IMAGE_W, IMAGE_H, FXP_COL_PANEL);
        text(dst, IMAGE_X + 20, IMAGE_Y + 110, s->tx_filename, FXP_COL_TEXT);
        text(dst, IMAGE_X + 20, IMAGE_Y + 144, s->status, FXP_COL_AMBER);
    } else {
        draw_image(s, dst, s->view_is_tx, IMAGE_X, IMAGE_Y, IMAGE_W, IMAGE_H);
        draw_scope(&s->scope, dst);
    }

    unsigned line = tx ? s->tx.line_idx : s->rx_lines_decoded;
    unsigned height = tx ? s->tx.height : s->rx_img_h;
    int bar = height ? (int)((line < height ? line : height) * IMAGE_W / height) : 0;
    K->gfx.fill_rect(dst, IMAGE_X, 394, IMAGE_W, 5, FXP_COL_PANEL);
    if (bar)
        K->gfx.fill_rect(dst, IMAGE_X, 394, bar, 5, tx ? FXP_COL_AMBER : FXP_COL_GREEN);
    fxp_rt_snprintf(buf, sizeof(buf), "%s %u/%u%s",
                    sstv_mode_short_name(tx ? s->tx.mode_id : s->rx_mode_id), line, height,
                    s->rx_late && !tx ? "  LATE LOCK" : "");
    text(dst, IMAGE_X + 4, 405, buf, FXP_COL_TEXT);

    const char *rx = s->rx_complete ? "Frame complete" :
                     s->rx_partial ? "Partial frame" :
                     s->rx_write ? "Decoding" : s->pcm_active ? "Listening" : "Waiting for audio";
    text(dst, SIDE_X + 4, 164, tx ? s->status : rx, tx ? FXP_COL_AMBER : FXP_COL_GREEN);
    fxp_rt_snprintf(buf, sizeof(buf), "AFC %d Hz  /  peak %u Hz",
                    sstv_dsp_rx_df_hz(&s->rx), s->scope.peak_hz);
    text(dst, SIDE_X + 4, 191, buf, FXP_COL_TEXT);
    if (s->save_task >= 0)
        text(dst, SIDE_X + 4, 217, "Saving BMP...", FXP_COL_AMBER);
    else if (s->rx_saved_name[0])
        text(dst, SIDE_X + 4, 217, s->rx_saved_name, FXP_COL_GREEN);

    fxp_rt_snprintf(buf, sizeof(buf), "RX %s", sstv_mode_short_name(s->cfg.rx_mode_idx));
    button(dst, SIDE_X, 248, 160, 48, buf, FXP_COL_ACCENT);
    fxp_rt_snprintf(buf, sizeof(buf), "TX %s", sstv_mode_short_name((uint8_t)(s->cfg.tx_mode_idx + 1u)));
    button(dst, SIDE_X + 168, 248, 160, 48, buf, FXP_COL_AMBER);
    button(dst, SIDE_X, 302, 160, 46, "RX / TX VIEW", FXP_COL_TEXT);
    button(dst, SIDE_X + 168, 302, 160, 46, "CLEAR RX", FXP_COL_TEXT);
    if (s->status && !tx)
        text(dst, SIDE_X + 4, 403, s->status, FXP_COL_AMBER);
}

static void draw_files(const struct sstv_app *s, struct fxp_surface *dst)
{
    draw_image(s, dst, 1, IMAGE_X, IMAGE_Y, IMAGE_W, IMAGE_H);
    text(dst, IMAGE_X + 4, 404, s->status ? s->status : s->tx_filename, FXP_COL_TEXT);
    text(dst, SIDE_X + 4, 44, "SD IMAGES", FXP_COL_ACCENT);
    for (unsigned i = 0; i < s->gallery_count; ++i) {
        char name[39];
        fxp_rt_strlcpy(name, s->gallery[i].name, sizeof(name));
        button(dst, SIDE_X, FILE_Y + (int)i * FILE_ROW_H, SIDE_W, FILE_ROW_H - 4,
               name, s->tx_img && fxp_rt_strcmp(s->gallery[i].name, s->tx_filename) == 0
                         ? FXP_COL_GREEN : FXP_COL_TEXT);
    }
    if (!s->gallery_count)
        text(dst, SIDE_X + 4, 86, "No BMP images found", FXP_COL_MUTED);
    button(dst, SIDE_X, 320, 160, 40, "PREVIOUS", s->gallery_offset ? FXP_COL_TEXT : FXP_COL_MUTED);
    button(dst, SIDE_X + 168, 320, 160, 40, "NEXT", s->gallery_more ? FXP_COL_TEXT : FXP_COL_MUTED);
    char buf[40];
    fxp_rt_snprintf(buf, sizeof(buf), "TX %s", sstv_mode_full_name((uint8_t)(s->cfg.tx_mode_idx + 1u)));
    button(dst, SIDE_X, 366, SIDE_W, 44, buf, FXP_COL_AMBER);
}

static void draw_setup(const struct sstv_app *s, struct fxp_surface *dst)
{
    char buf[44];
    static const char *const scales[] = {"FIT", "1:1", "FILL", "4:3"};
    static const char *const cards[] = {"COLOR BARS", "GRID + BARS", "GRAY RAMP"};
    for (unsigned i = 0; i < 8u; ++i)
        button(dst, 8 + (int)(i % 2u) * 176, 46 + (int)(i / 2u) * 84, 168, 70,
               sstv_qsy_label(i), FXP_COL_TEXT);

    button(dst, 372, 46, 132, 42, s->cfg.late_lock ? "LATE LOCK ON" : "LATE LOCK OFF", FXP_COL_TEXT);
    button(dst, 516, 46, 132, 42, s->cfg.autosave ? "AUTOSAVE ON" : "AUTOSAVE OFF", FXP_COL_TEXT);
    button(dst, 660, 46, 132, 42, s->cfg.tx_confirm ? "CONFIRM ON" : "CONFIRM OFF", FXP_COL_TEXT);
    fxp_rt_snprintf(buf, sizeof(buf), "VIEW %s", scales[s->cfg.view_scale]);
    button(dst, 372, 98, 204, 42, buf, FXP_COL_TEXT);
    button(dst, 588, 98, 204, 42, s->cfg.afc_fixed ? "AFC MANUAL" : "AFC AUTO", FXP_COL_TEXT);
    button(dst, 372, 150, 70, 42, "-", FXP_COL_TEXT);
    button(dst, 722, 150, 70, 42, "+", FXP_COL_TEXT);
    fxp_rt_snprintf(buf, sizeof(buf), "AFC OFFSET  %d Hz", s->cfg.afc_manual_hz);
    text(dst, 495, 164, buf, FXP_COL_TEXT);
    button(dst, 372, 202, 70, 42, "-", FXP_COL_TEXT);
    button(dst, 722, 202, 70, 42, "+", FXP_COL_TEXT);
    fxp_rt_snprintf(buf, sizeof(buf), "SLANT  %d ppm", s->cfg.slant_ppm);
    text(dst, 495, 216, buf, FXP_COL_TEXT);
    button(dst, 372, 254, 204, 42, s->cfg.overlay_en ? "OVERLAY ON" : "OVERLAY OFF", FXP_COL_TEXT);
    button(dst, 588, 254, 204, 42, "EDIT OVERLAY", FXP_COL_ACCENT);
    text(dst, 378, 306, s->cfg.overlay_text, FXP_COL_MUTED);
    button(dst, 372, 330, 420, 42, cards[s->cfg.test_style], FXP_COL_TEXT);
    if (s->status)
        text(dst, 376, 397, s->status, FXP_COL_AMBER);
}

static void draw_overlay(const struct sstv_app *s, struct fxp_surface *dst)
{
    text(dst, 28, 66, "TX OVERLAY TEXT", FXP_COL_ACCENT);
    K->gfx.fill_rect(dst, 28, 92, 744, 40, FXP_COL_PANEL);
    text(dst, 40, 105, s->overlay_edit, FXP_COL_TEXT);
    for (unsigned i = 0; i < sizeof(KBD_KEYS) - 1u; ++i) {
        char key[] = {KBD_KEYS[i], '\0'};
        button(dst, KBD_X + (int)(i % 10u) * KBD_W, KBD_Y + (int)(i / 10u) * KBD_H,
               KBD_W - 4, KBD_H - 4, key[0] == ' ' ? "SPACE" : key, FXP_COL_TEXT);
    }
}

static const char *const SOFTKEYS[][6] = {
    [SSTV_OPERATE]  = {"BACK", "RX / TX", "FILES", "SAVE BMP", "SETUP", "SEND"},
    [SSTV_FILES]    = {"BACK", "RESCAN", "TEST CARD", "SETUP", NULL, "SEND"},
    [SSTV_SETUP]    = {"BACK", "SAVE CFG", "RESET CFG", "CLEAR RX", "FILES", NULL},
    [SSTV_FULLVIEW] = {"BACK", "RX / TX", "SAVE BMP", "USE RX AS TX", NULL, "SEND"},
    [SSTV_OVERLAY]  = {"CANCEL", "CLEAR", "DELETE", NULL, NULL, "APPLY"},
    [SSTV_CONFIRM]  = {"CANCEL", NULL, NULL, NULL, NULL, "CONFIRM TX"},
};

void sstv_draw(struct sstv_app *s)
{
    struct fxp_fb_buf fb;
    if (K->gfx.acquire_back(&fb, 0) != 0)
        return;
    struct fxp_surface *dst = &fb.surf;
    K->gfx.fill_rect(dst, 0, 0, FXP_SCREEN_W, FXP_SCREEN_H, FXP_COL_BG);
    K->gfx.fill_rect(dst, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H, FXP_COL_TOPBAR);

    static const char *const titles[] = {
        "SSTV MULTIMODE", "SSTV FILES", "SSTV SETUP", "SSTV FULL VIEW", "SSTV OVERLAY", "SSTV TX PREVIEW"
    };
    struct fxp_radio_state rs;
    K->radio.get_state(&rs);
    unsigned hz = (unsigned)rs.vfo_a_hz;
    char freq[32];
    fxp_rt_snprintf(freq, sizeof(freq), "%u.%03u.%03u Hz", hz / 1000000u, (hz / 1000u) % 1000u, hz % 1000u);
    text(dst, 12, 11, titles[s->page], FXP_COL_ACCENT);
    text(dst, 664, 11, freq, FXP_COL_TEXT);

    switch (s->page) {
    case SSTV_OPERATE: draw_operate(s, dst); break;
    case SSTV_FILES: draw_files(s, dst); break;
    case SSTV_SETUP: draw_setup(s, dst); break;
    case SSTV_OVERLAY: draw_overlay(s, dst); break;
    case SSTV_FULLVIEW:
        draw_image(s, dst, s->view_is_tx, 8, 40, 784, 386);
        break;
    case SSTV_CONFIRM: {
        draw_image(s, dst, 1, 160, 42, 480, 322);
        char buf[68];
        uint8_t mode = (uint8_t)(s->cfg.tx_mode_idx + 1u);
        fxp_rt_snprintf(buf, sizeof(buf), "Send %s  /  %s?", s->tx_filename, sstv_mode_short_name(mode));
        text(dst, 160, 388, buf, FXP_COL_AMBER);
        break;
    }
    }
    for (unsigned i = 0; i < 6u; ++i) {
        const char *label = SOFTKEYS[s->page][i];
        if (s->tx_phase != SSTV_TX_IDLE)
            label = i == 5u ? "STOP TX" : NULL;
        if (label)
            button(dst, (int)i * KEY_W + 2, FXP_SOFTBAR_Y + 2, KEY_W - 3, 44,
                   label, i == 5u ? FXP_COL_AMBER : FXP_COL_TEXT);
    }
    K->gfx.present();
    s->last_draw_ms = K->time.now_ms();
    s->dirty = 0u;
}

static void open_files(struct sstv_app *s)
{
    if (s->save_task >= 0) {
        s->status = "Wait for BMP save";
        return;
    }
    s->page = SSTV_FILES;
    s->gallery_offset = 0u;
    sstv_gallery_refresh(s);
}

static void select_bmp(struct sstv_app *s, const char *name)
{
    if (s->save_task >= 0) {
        s->status = "Wait for BMP save";
        return;
    }
    if (sstv_bmp_load_tx(s, name) == 0) {
        s->status = NULL;
        s->view_is_tx = 1u;
    } else {
        s->tx_img = NULL;
        s->tx_filename[0] = '\0';
        s->status = "BMP unavailable or invalid";
    }
}

static void test_card(struct sstv_app *s)
{
    if (sstv_gen_test_card(s, s->cfg.test_style) == 0) {
        s->view_is_tx = 1u;
        s->status = NULL;
    } else {
        s->status = "Image buffer is busy";
    }
}

static void cycle_tx(struct sstv_app *s)
{
    if (s->save_task >= 0) {
        s->status = "Wait for BMP save";
        return;
    }
    s->cfg.tx_mode_idx = (uint8_t)((s->cfg.tx_mode_idx + 1u) % (SSTV_MODE_COUNT - 1u));
    if (fxp_rt_strcmp(s->tx_filename, "TEST CARD") == 0) {
        s->tx_img = NULL;
        test_card(s);
    } else if (s->tx_filename[0] && fxp_rt_strcmp(s->tx_filename, "RX IMAGE") != 0) {
        char name[SSTV_FILE_NAME_CAP];
        fxp_rt_strlcpy(name, s->tx_filename, sizeof(name));
        select_bmp(s, name);
    }
}

static void save_bmp(struct sstv_app *s)
{
    if (sstv_bmp_save_rx(s) != 0)
        s->status = s->save_task >= 0 ? "Already saving BMP" : "No finished RX image";
}

static void use_rx_as_tx(struct sstv_app *s)
{
    if (!s->rx_img || (!s->rx_complete && !s->rx_partial)) {
        s->status = "No finished RX image";
        return;
    }
    const uint16_t *src = s->rx_img;
    uint16_t w = s->rx_img_w;
    uint16_t h = s->rx_img_h;
    uint16_t *dst = sstv_ensure_img_buf(s, 1, w, h);
    if (!dst) {
        s->status = "Image buffer is saving";
        return;
    }
    if (src != dst)
        fxp_rt_memcpy(dst, src, (size_t)w * h * sizeof(*dst));
    fxp_rt_strlcpy(s->tx_filename, "RX IMAGE", sizeof(s->tx_filename));
    s->view_is_tx = 1u;
    s->status = NULL;
}

static void handle_softkey(struct sstv_app *s, unsigned key)
{
    if (key == 0u) {
        sstv_back(s);
        return;
    }
    switch (s->page) {
    case SSTV_OPERATE:
        if (key == 1u) s->view_is_tx ^= 1u;
        if (key == 2u) open_files(s);
        if (key == 3u) save_bmp(s);
        if (key == 4u) s->page = SSTV_SETUP;
        if (key == 5u) sstv_request_tx(s);
        break;
    case SSTV_FILES:
        if (key == 1u) open_files(s);
        if (key == 2u) test_card(s);
        if (key == 3u) s->page = SSTV_SETUP;
        if (key == 5u) sstv_request_tx(s);
        break;
    case SSTV_SETUP:
        if (key == 1u) {
            if (s->save_task >= 0)
                s->status = "Wait for BMP save";
            else
                s->status = sstv_config_write(&s->cfg) == 0 ? "Settings saved" : "Settings save failed";
        }
        if (key == 2u) {
            sstv_reset_config(s);
            sstv_apply_dsp_cfg(s);
            s->status = "Defaults restored";
        }
        if (key == 3u) sstv_clear_rx(s);
        if (key == 4u) open_files(s);
        break;
    case SSTV_FULLVIEW:
        if (key == 1u) s->view_is_tx ^= 1u;
        if (key == 2u) save_bmp(s);
        if (key == 3u) use_rx_as_tx(s);
        if (key == 5u) sstv_request_tx(s);
        break;
    case SSTV_OVERLAY:
        if (key == 1u) s->overlay_edit[0] = '\0';
        if (key == 2u) {
            size_t n = fxp_rt_strlen(s->overlay_edit);
            if (n) s->overlay_edit[n - 1u] = '\0';
        }
        if (key == 5u) {
            fxp_rt_strlcpy(s->cfg.overlay_text, s->overlay_edit, sizeof(s->cfg.overlay_text));
            s->page = SSTV_SETUP;
        }
        break;
    case SSTV_CONFIRM:
        if (key == 5u) {
            s->page = s->confirm_parent;
            sstv_start_tx(s);
        }
        break;
    }
}

static void touch_setup(struct sstv_app *s, int x, int y)
{
    if (x >= 8 && x < 352 && y >= 46 && y < 382) {
        unsigned col = (unsigned)(x - 8) / 176u;
        unsigned row = (unsigned)(y - 46) / 84u;
        sstv_qsy(s, row * 2u + col);
        return;
    }
    if (x < 372)
        return;
    if (y >= 46 && y < 88) {
        if (x < 510) s->cfg.late_lock ^= 1u;
        else if (x < 654) s->cfg.autosave ^= 1u;
        else s->cfg.tx_confirm ^= 1u;
    } else if (y >= 98 && y < 140) {
        if (x < 582) s->cfg.view_scale = (uint8_t)((s->cfg.view_scale + 1u) % 4u);
        else s->cfg.afc_fixed ^= 1u;
    } else if (y >= 150 && y < 192 && (x < 442 || x >= 722)) {
        sstv_adjust_afc(s, x < 442 ? -10 : 10);
    } else if (y >= 202 && y < 244 && (x < 442 || x >= 722)) {
        int ppm = s->cfg.slant_ppm + (x < 442 ? -250 : 250);
        if (ppm >= -5000 && ppm <= 5000) s->cfg.slant_ppm = (int16_t)ppm;
    } else if (y >= 254 && y < 296) {
        if (x < 582) s->cfg.overlay_en ^= 1u;
        else {
            fxp_rt_strlcpy(s->overlay_edit, s->cfg.overlay_text, sizeof(s->overlay_edit));
            s->page = SSTV_OVERLAY;
        }
    } else if (y >= 330 && y < 372) {
        s->cfg.test_style = (uint8_t)((s->cfg.test_style + 1u) % 3u);
        if (fxp_rt_strcmp(s->tx_filename, "TEST CARD") == 0)
            test_card(s);
    }
    sstv_apply_dsp_cfg(s);
}

void sstv_handle_touch(struct sstv_app *s, int x, int y)
{
    if (x < 0 || x >= FXP_SCREEN_W || y < 0 || y >= FXP_SCREEN_H)
        return;
    s->dirty = 1u;
    if (s->tx_phase != SSTV_TX_IDLE) {
        if (y >= FXP_SOFTBAR_Y && x >= KEY_W * 5)
            sstv_stop_tx(s, "SSTV TX cancelled");
        return;
    }
    if (y >= FXP_SOFTBAR_Y) {
        unsigned key = (unsigned)x / KEY_W;
        if (key < 6u)
            handle_softkey(s, key);
        return;
    }

    if ((s->page == SSTV_OPERATE || s->page == SSTV_FILES) &&
        x >= IMAGE_X && x < IMAGE_X + IMAGE_W && y >= IMAGE_Y && y < IMAGE_Y + IMAGE_H) {
        s->full_parent = s->page;
        if (s->page == SSTV_FILES) s->view_is_tx = 1u;
        s->page = SSTV_FULLVIEW;
    } else if (s->page == SSTV_FULLVIEW && y >= IMAGE_Y) {
        sstv_back(s);
    } else if (s->page == SSTV_OPERATE && x >= SIDE_X) {
        if (y >= 248 && y < 296) {
            if (x >= SIDE_X + 164) cycle_tx(s);
            else {
                s->cfg.rx_mode_idx = (uint8_t)((s->cfg.rx_mode_idx + 1u) % SSTV_MODE_COUNT);
                sstv_apply_dsp_cfg(s);
            }
        } else if (y >= 302 && y < 348) {
            if (x >= SIDE_X + 164) sstv_clear_rx(s);
            else s->view_is_tx ^= 1u;
        }
    } else if (s->page == SSTV_FILES && x >= SIDE_X) {
        if (y >= FILE_Y && y < FILE_Y + SSTV_GALLERY_CAP * FILE_ROW_H) {
            unsigned idx = (unsigned)(y - FILE_Y) / FILE_ROW_H;
            if (idx < s->gallery_count) select_bmp(s, s->gallery[idx].name);
        } else if (y >= 320 && y < 360) {
            if (s->save_task >= 0) {
                s->status = "Wait for BMP save";
            } else if (x < SIDE_X + 164 && s->gallery_offset) {
                s->gallery_offset -= SSTV_GALLERY_CAP;
                sstv_gallery_refresh(s);
            } else if (x >= SIDE_X + 164 && s->gallery_more) {
                s->gallery_offset += SSTV_GALLERY_CAP;
                sstv_gallery_refresh(s);
            }
        } else if (y >= 366 && y < 410) {
            cycle_tx(s);
        }
    } else if (s->page == SSTV_SETUP) {
        touch_setup(s, x, y);
    } else if (s->page == SSTV_OVERLAY && x >= KBD_X && x < KBD_X + 10 * KBD_W &&
               y >= KBD_Y && y < KBD_Y + 4 * KBD_H) {
        unsigned idx = (unsigned)(y - KBD_Y) / KBD_H * 10u + (unsigned)(x - KBD_X) / KBD_W;
        size_t n = fxp_rt_strlen(s->overlay_edit);
        if (idx < sizeof(KBD_KEYS) - 1u && n < SSTV_OVERLAY_MAX) {
            s->overlay_edit[n] = KBD_KEYS[idx];
            s->overlay_edit[n + 1u] = '\0';
        }
    }
}
