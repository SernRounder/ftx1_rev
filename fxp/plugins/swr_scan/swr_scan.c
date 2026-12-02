#include "../../include/fxp_sdk.h"
#include "../../sdk_rt/fxp_sdk_rt.h"

enum {
    SWR_PTS = 101,
    SWR_MID = SWR_PTS / 2,
    SCAN_START_MS = 1500,
    SCAN_PROGRESS_MS = 5000,
    CLOSE_SETTLE_MS = 750,
    DRAW_MS = 50,

    GRAPH_X = 20,
    GRAPH_Y = 58,
    GRAPH_W = 760,
    GRAPH_H = 264,
    PLOT_L = GRAPH_X + 44,
    PLOT_T = GRAPH_Y + 10,
    PLOT_W = GRAPH_W - 44 - 14,
    PLOT_H = GRAPH_H - 10 - 26,
    BUTTON_Y = 444,
    BUTTON_W = FXP_SCREEN_W / 6,
    LABEL_FONT = 20,
    LABEL_CHAR_W = 12,
    READING_FONT = 24,
};

enum swr_phase { SWR_IDLE, SWR_STARTING, SWR_RUNNING, SWR_CLOSING };
enum swr_button { BACK, SCAN, SPAN, TUNE_MIN, CLEAR, SAVE_CSV };

struct swr_app {
    const struct fxp_v2_ctx *k;
    uint64_t center_hz;
    uint64_t tune_hz;
    uint16_t points[SWR_PTS];
    uint16_t min_vswr;
    uint8_t min_idx;
    uint8_t cursor_idx;
    uint8_t span_idx;
    uint8_t point;
    uint8_t error_code;
    uint8_t hw_seen;
    uint8_t done;
    uint8_t dirty;
    uint8_t touch_down;
    int16_t touch_x, touch_y;
    enum swr_phase phase;
    const char *message;
    uint32_t phase_ms;
    uint32_t last_draw_ms;

    int save_task;
    int save_result;
    unsigned csv_center_khz;
    size_t csv_bytes;
    char csv_buf[4096];
    _Alignas(8) uint8_t io_stack[8192];
};

static const uint32_t span_steps_hz[] = {500u, 1000u, 5000u, 10000u};
static const char *const span_labels[] = {"50 kHz", "100 kHz", "500 kHz", "1 MHz"};
static const uint16_t y_ticks[] = {100u, 150u, 200u, 300u, 500u};

static int swr_y_for_x100(uint16_t vswr)
{
    static const uint8_t pct[] = {0u, 22u, 40u, 68u, 100u};
    int frac = 100;
    if (vswr <= y_ticks[0]) {
        frac = 0;
    } else {
        for (unsigned i = 1u; i < 5u; ++i) {
            if (vswr <= y_ticks[i]) {
                frac = pct[i - 1u] + (vswr - y_ticks[i - 1u]) * (pct[i] - pct[i - 1u]) /
                                     (y_ticks[i] - y_ticks[i - 1u]);
                break;
            }
        }
    }
    return PLOT_T + PLOT_H - (frac * (PLOT_H - 4)) / 100 - 2;
}

static int swr_x_for_pt(int idx)
{
    return PLOT_L + idx * (PLOT_W - 1) / (SWR_PTS - 1);
}

static uint64_t freq_for_pt(const struct swr_app *s, int idx)
{
    int64_t hz = (int64_t)s->center_hz + (int64_t)(idx - SWR_MID) * span_steps_hz[s->span_idx];
    return hz > 0 ? (uint64_t)hz : 0u;
}

static void fmt_vswr(uint16_t x100, char *out, size_t cap)
{
    if (x100 < 100u)
        fxp_rt_strlcpy(out, "-.--", cap);
    else if (x100 >= 999u)
        fxp_rt_strlcpy(out, ">9.9", cap);
    else
        fxp_rt_snprintf(out, cap, "%u.%02u", (unsigned)(x100 / 100u), (unsigned)(x100 % 100u));
}

static void fmt_mhz(uint64_t hz, char *out, size_t cap)
{
    unsigned mhz = (unsigned)(hz / 1000000ull);
    unsigned khz = (unsigned)((hz / 1000ull) % 1000ull);
    unsigned h100 = (unsigned)((hz / 100ull) % 10ull);
    fxp_rt_snprintf(out, cap, "%u.%03u.%u", mhz, khz, h100);
}

static uint16_t color_for_vswr(uint16_t x100)
{
    if (x100 < 150u) return FXP_COL_GREEN;
    if (x100 <= 250u) return FXP_COL_AMBER;
    return FXP_COL_RED;
}

static int sweep_active(const struct swr_app *s)
{
    return s->phase == SWR_STARTING || s->phase == SWR_RUNNING;
}

static void draw_plot(const struct swr_app *s, struct fxp_surface *dst)
{
    const struct fxp_gfx_ops *g = &s->k->gfx;
    const uint16_t grid = FXP_RGB565(28, 40, 56);
    const uint16_t grid_ref = FXP_RGB565(40, 74, 52);

    g->round_card(dst, GRAPH_X, GRAPH_Y, GRAPH_W, GRAPH_H, 6,
                  FXP_RGB565(12, 16, 24), FXP_COL_BLACK, FXP_COL_BORDER, 0);
    g->rect(dst, PLOT_L, PLOT_T, PLOT_W, PLOT_H, FXP_COL_BORDER);

    static const char *const labels[] = {"1.0", "1.5", "2.0", "3.0", "5.0"};
    for (unsigned i = 0; i < 5u; ++i) {
        int y = swr_y_for_x100(y_ticks[i]);
        g->line(dst, PLOT_L + 1, y, PLOT_L + PLOT_W - 2, y, (i == 1u || i == 2u) ? grid_ref : grid);
        g->text(dst, GRAPH_X + 6, y - LABEL_FONT / 2, labels[i], LABEL_FONT,
                FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
    }

    for (int i = 0; i < SWR_PTS; i += 25) {
        int x = swr_x_for_pt(i);
        char label[16];
        fmt_mhz(freq_for_pt(s, i), label, sizeof(label));
        int label_w = (int)fxp_rt_strlen(label) * LABEL_CHAR_W;
        int tx = x - label_w / 2;
        int right = PLOT_L + PLOT_W - label_w;
        if (tx < PLOT_L) tx = PLOT_L;
        if (tx > right) tx = right;
        g->line(dst, x, PLOT_T + 1, x, PLOT_T + PLOT_H - 2, grid);
        g->text(dst, tx, PLOT_T + PLOT_H + 4, label, LABEL_FONT,
                i == SWR_MID ? FXP_COL_FOCUS : FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
    }

    int cursor_x = swr_x_for_pt(s->cursor_idx);
    g->line(dst, cursor_x, PLOT_T + 1, cursor_x, PLOT_T + PLOT_H - 2, FXP_COL_FOCUS);
    if (s->phase == SWR_RUNNING) {
        int x = swr_x_for_pt(s->point);
        g->line(dst, x, PLOT_T + 1, x, PLOT_T + PLOT_H - 2, FXP_COL_RED);
    }

    int prev_valid = 0, px = 0, py = 0;
    for (int i = 0; i < SWR_PTS; ++i) {
        uint16_t v = s->points[i];
        if (v < 100u) {
            prev_valid = 0;
            continue;
        }
        int x = swr_x_for_pt(i);
        int y = swr_y_for_x100(v);
        uint16_t col = color_for_vswr(v);
        if (prev_valid) {
            g->aa_line(dst, (float)px, (float)py, (float)x, (float)y, col, 255u);
            g->aa_line(dst, (float)px, (float)(py + 1), (float)x, (float)(y + 1), col, 180u);
        } else {
            g->aa_dot(dst, (float)x, (float)y, 1.5f, col, 255u);
        }
        px = x;
        py = y;
        prev_valid = 1;
    }

    if (s->min_vswr) {
        int x = swr_x_for_pt(s->min_idx);
        int y = swr_y_for_x100(s->min_vswr);
        g->aa_dot(dst, (float)x, (float)y, 5.0f, FXP_COL_ACCENT, 255u);
        g->aa_dot(dst, (float)x, (float)y, 2.5f, FXP_COL_TEXT, 255u);
    }
}

static void draw(struct swr_app *s, uint32_t now)
{
    struct fxp_fb_buf fb;
    const struct fxp_gfx_ops *g = &s->k->gfx;
    if (g->acquire_back(&fb, 0) != 0)
        return;
    struct fxp_surface *dst = &fb.surf;
    g->fill_rect(dst, 0, 0, FXP_SCREEN_W, FXP_SCREEN_H, FXP_COL_BG);
    g->fill_rect(dst, 0, 0, FXP_SCREEN_W, 48, FXP_COL_TOPBAR);
    g->text(dst, GRAPH_X, 12, "SWR SCANNER", 24u, FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
    g->text(dst, 660, 14, "101 POINTS", LABEL_FONT, FXP_COL_MUTED, 0u, FXP_GFX_TRANSPARENT);
    draw_plot(s, dst);

    static const char *const metrics[] = {"MIN SWR", "CURSOR FREQ", "CURSOR SWR", "SPAN / STATE"};
    static const uint16_t colors[] = {FXP_COL_GREEN, FXP_COL_FOCUS, FXP_COL_ACCENT, FXP_COL_AMBER};
    char values[4][24];
    fmt_vswr(s->min_vswr, values[0], sizeof(values[0]));
    fmt_mhz(freq_for_pt(s, s->cursor_idx), values[1], sizeof(values[1]));
    fmt_vswr(s->points[s->cursor_idx], values[2], sizeof(values[2]));
    const char *span = span_labels[s->span_idx];
    if (s->error_code) {
        int err = '0' + s->error_code;
        fxp_rt_snprintf(values[3], sizeof(values[3]), "%s ERR%c", span, err <= 'Z' ? err : '?');
    } else if (s->phase == SWR_RUNNING) {
        fxp_rt_snprintf(values[3], sizeof(values[3]), "%s %u%%", span, (unsigned)s->point);
    } else {
        const char *status = s->phase == SWR_STARTING ? "START" :
                             s->phase == SWR_CLOSING ? "WAIT" : s->min_vswr ? "DATA" : "IDLE";
        fxp_rt_snprintf(values[3], sizeof(values[3]), "%s %s", span, status);
    }
    for (int i = 0; i < 4; ++i) {
        int x = GRAPH_X + i * 192;
        g->round_card(dst, x, 334, 184, 76, 6, FXP_COL_PANEL, FXP_COL_TOPBAR, FXP_COL_BORDER, 0);
        g->text(dst, x + 10, 343, metrics[i], LABEL_FONT, FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
        g->text(dst, x + 10, 368, values[i], i == 3 ? LABEL_FONT : READING_FONT,
                colors[i], 0u, FXP_GFX_TRANSPARENT);
    }
    if (s->message)
        g->text(dst, GRAPH_X, 418, s->message, LABEL_FONT, FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);

    const int active = sweep_active(s);
    const char *buttons[] = {"BACK", active ? "STOP" : "SCAN", "SPAN", "TUNE MIN", "CLEAR", "SAVE CSV"};
    g->fill_rect(dst, 0, BUTTON_Y, FXP_SCREEN_W, FXP_SCREEN_H - BUTTON_Y, FXP_COL_TOPBAR);
    for (int i = BACK; i <= SAVE_CSV; ++i) {
        int x = i * BUTTON_W + 4;
        int w = BUTTON_W - 8;
        uint16_t border = FXP_COL_BORDER;
        uint16_t bg = FXP_COL_PANEL_ALT;
        if (i == SCAN) {
            border = active ? FXP_COL_RED : FXP_COL_ACCENT;
            bg = active ? FXP_RGB565(152, 32, 44) : FXP_RGB565(12, 84, 128);
        }
        int tx = x + (w - (int)fxp_rt_strlen(buttons[i]) * LABEL_CHAR_W) / 2;
        g->round_card(dst, x, BUTTON_Y + 3, w, 30, 6, bg, bg, border, 0);
        g->text(dst, tx, BUTTON_Y + 8, buttons[i], LABEL_FONT, FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
    }
    s->k->gfx.present();
    s->last_draw_ms = now;
    s->dirty = 0u;
}

static void show(struct swr_app *s, const char *message)
{
    s->message = message;
    s->dirty = 1u;
}

static void read_center(struct swr_app *s)
{
    struct fxp_radio_state rs = {0};
    s->k->radio.get_state(&rs);
    if (rs.vfo_a_hz)
        s->center_hz = rs.vfo_a_hz;
}

static void clear_data(struct swr_app *s)
{
    fxp_rt_memset(s->points, 0, sizeof(s->points));
    s->cursor_idx = SWR_MID;
    s->min_idx = SWR_MID;
    s->min_vswr = 0u;
    s->point = 0u;
    s->error_code = 0u;
}

static void start_scan(struct swr_app *s, uint32_t now)
{
    if (s->phase == SWR_CLOSING) {
        show(s, "WAITING FOR RADIO");
        return;
    }
    if (s->k->radio.swr_start(s->span_idx) != 0) {
        show(s, "SWR START DENIED");
        return;
    }
    read_center(s);
    clear_data(s);
    s->hw_seen = 0u;
    s->phase = SWR_STARTING;
    s->phase_ms = now;
    show(s, "STARTING SWEEP");
}

static void close_scan(struct swr_app *s, uint32_t now, int stop)
{
    if (stop)
        s->k->radio.swr_stop();
    s->k->radio.swr_close();
    s->phase = SWR_CLOSING;
    s->phase_ms = now;
}

static void copy_results(struct swr_app *s, const struct fxp_swr_status *cur)
{
    if (cur->center_hz && cur->center_hz != s->center_hz) {
        s->center_hz = cur->center_hz;
        s->dirty = 1u;
    }
    for (unsigned i = 0; i < SWR_PTS; ++i) {
        uint16_t v = cur->vswr_x100[i];
        if (v >= 100u && s->points[i] != v) {
            s->points[i] = v;
            s->dirty = 1u;
        }
    }
    s->min_vswr = 0u;
    for (unsigned i = 0; i < SWR_PTS; ++i) {
        uint16_t v = s->points[i];
        if (v && (!s->min_vswr || v < s->min_vswr)) {
            s->min_vswr = v;
            s->min_idx = (uint8_t)i;
        }
    }
}

static void tune_min(struct swr_app *s)
{
    uint64_t hz = s->tune_hz;
    s->tune_hz = 0u;
    if (fxp_cat_set_freq_hz(s->k, 0u, hz) == 0)
        show(s, "QSY TO MIN SWR");
    else
        show(s, "TUNE FAILED");
}

static void poll_radio(struct swr_app *s, uint32_t now)
{
    if (s->phase == SWR_IDLE)
        return;
    struct fxp_swr_status cur;
    if (s->k->radio.swr_poll(&cur) != 0)
        return;

    if (s->phase == SWR_CLOSING) {
        if (cur.hw_open) {
            s->hw_seen = 1u;
        } else if (s->hw_seen || now - s->phase_ms >= CLOSE_SETTLE_MS) {
            s->phase = SWR_IDLE;
            s->dirty = 1u;
            if (s->tune_hz)
                tune_min(s);
        }
        return;
    }

    if (cur.hw_open) {
        s->hw_seen = 1u;
        if (cur.state == 1u || cur.state == 2u || s->phase == SWR_RUNNING)
            copy_results(s, &cur);
        if (cur.error_code) {
            s->error_code = cur.error_code;
            close_scan(s, now, cur.state == 1u);
            show(s, "SWEEP FAILED");
            return;
        }
        if (cur.state == 1u && cur.point < SWR_PTS &&
            (s->phase == SWR_STARTING || s->point != cur.point)) {
            s->phase = SWR_RUNNING;
            s->point = cur.point;
            s->phase_ms = now;
            show(s, NULL);
        } else if (cur.state != 1u && (s->phase == SWR_RUNNING || s->points[SWR_PTS - 1])) {
            close_scan(s, now, 0);
            show(s, s->points[SWR_PTS - 1] ? "SWEEP COMPLETE" : "SWEEP ENDED EARLY");
            return;
        }
    }
    if (s->phase == SWR_STARTING && now - s->phase_ms >= SCAN_START_MS) {
        close_scan(s, now, 1);
        show(s, "SWR START TIMEOUT");
    } else if (s->phase == SWR_RUNNING && !cur.hw_open) {
        close_scan(s, now, 0);
        show(s, "SWEEP INTERRUPTED");
    } else if (s->phase == SWR_RUNNING && now - s->phase_ms >= SCAN_PROGRESS_MS) {
        close_scan(s, now, 1);
        show(s, "SWEEP TIMEOUT");
    }
}

#define SWR_DIR "I:\\FTX-1\\PLUGINS\\DATA\\swrscan\\"

static int write_csv(const struct swr_app *s)
{
    const struct fxp_fs_ops *fs = &s->k->fs;
    static const char tmp[] = SWR_DIR "SWR_TMP.CSV";
    char path[80];
    /* Retain earlier measurements when exporting multiple sweeps at the same center. */
    for (unsigned i = 0u; i < 100u; ++i) {
        if (i == 0u)
            fxp_rt_snprintf(path, sizeof(path), SWR_DIR "SWR_%uK.CSV", s->csv_center_khz);
        else
            fxp_rt_snprintf(path, sizeof(path), SWR_DIR "SWR_%uK_%02u.CSV", s->csv_center_khz, i);
        fxp_file_t *old = fs->fopen(path, "rb");
        if (!old)
            break;
        if (fs->fclose(old) != 0 || i == 99u)
            return -1;
    }

    fxp_file_t *f = fs->fopen(tmp, "wb");
    if (!f)
        return -1;
    size_t written = fs->fwrite(s->csv_buf, s->csv_bytes, f);
    if (fs->fclose(f) == 0 && written == s->csv_bytes && fs->rename(tmp, path) == 0)
        return 0;
    fs->remove(tmp);
    return -1;
}

static void save_worker(void *arg)
{
    struct swr_app *s = arg;
    int result = write_csv(s);
    __atomic_store_n(&s->save_result, result, __ATOMIC_RELEASE);
}

static void save_csv(struct swr_app *s)
{
    if (s->save_task >= 0) {
        show(s, "CSV WRITE IN PROGRESS");
        return;
    }
    if (!s->min_vswr) {
        show(s, "NO SWR DATA TO SAVE");
        return;
    }

    static const char header[] = "index,freq_hz,vswr\r\n";
    size_t pos = sizeof(header) - 1u;
    fxp_rt_memcpy(s->csv_buf, header, pos);
    for (int i = 0; i < SWR_PTS; ++i) {
        char vs[8];
        fmt_vswr(s->points[i], vs, sizeof(vs));
        size_t remaining = sizeof(s->csv_buf) - pos;
        int n = fxp_rt_snprintf(s->csv_buf + pos, remaining, "%d,%llu,%s\r\n",
                                i, (unsigned long long)freq_for_pt(s, i), vs);
        if (n < 0 || (size_t)n >= remaining) {
            show(s, "CSV FORMAT FAILED");
            return;
        }
        pos += (size_t)n;
    }
    s->csv_center_khz = (unsigned)(s->center_hz / 1000ull);
    s->csv_bytes = pos;
    s->save_task = s->k->rtos.task_create(save_worker, s, s->io_stack, sizeof(s->io_stack),
                                         FXP_PRIO_IO, "swr-csv");
    show(s, s->save_task < 0 ? "CSV WRITE FAILED" : "WRITING CSV TO SD...");
}

static void poll_save(struct swr_app *s, uint32_t timeout)
{
    if (s->save_task >= 0 && s->k->rtos.task_join(s->save_task, timeout) == 0) {
        s->save_task = -1;
        int result = __atomic_load_n(&s->save_result, __ATOMIC_ACQUIRE);
        show(s, result == 0 ? "SAVED CSV TO SD" : "CSV WRITE FAILED");
    }
}

static void press(struct swr_app *s, int button)
{
    uint32_t now = s->k->time.now_ms();
    switch (button) {
    case BACK:
        if (!sweep_active(s)) {
            s->done = 1u;
            break;
        }
        close_scan(s, now, 1);
        show(s, "SWEEP STOPPED");
        break;
    case SCAN:
        if (sweep_active(s)) {
            close_scan(s, now, 1);
            show(s, "SWEEP STOPPED");
        } else {
            start_scan(s, now);
        }
        break;
    case SPAN:
        if (s->phase != SWR_IDLE) {
            show(s, "STOP SWEEP BEFORE SPAN CHANGE");
            break;
        }
        s->span_idx = (s->span_idx + 1u) % 4u;
        read_center(s);
        clear_data(s);
        show(s, NULL);
        break;
    case TUNE_MIN:
        if (!s->min_vswr) {
            show(s, "RUN SCAN FIRST");
            break;
        }
        s->cursor_idx = s->min_idx;
        s->tune_hz = freq_for_pt(s, s->min_idx);
        if (s->phase == SWR_IDLE) {
            tune_min(s);
        } else {
            if (sweep_active(s))
                close_scan(s, now, 1);
            show(s, "WAITING TO TUNE");
        }
        break;
    case CLEAR:
        if (sweep_active(s))
            close_scan(s, now, 1);
        s->tune_hz = 0u;
        clear_data(s);
        show(s, NULL);
        break;
    case SAVE_CSV:
        save_csv(s);
        break;
    }
}

static void set_cursor(struct swr_app *s, int idx)
{
    if (idx < 0) idx = 0;
    if (idx >= SWR_PTS) idx = SWR_PTS - 1;
    s->cursor_idx = (uint8_t)idx;
    s->dirty = 1u;
}

static void poll_input(struct swr_app *s)
{
    struct fxp_input_event ev;
    for (unsigned i = 0; !s->done && i < 32u && s->k->input.poll(&ev) > 0; ++i) {
        if (ev.type == FXP_IN_KEY && ev.code == FXP_KEY_BACK && ev.action == FXP_KEY_PRESS) {
            s->touch_down = 0u;
            press(s, BACK);
        } else if (ev.type == FXP_IN_DIAL && (ev.code == FXP_DIAL_MAIN || ev.code == FXP_DIAL_SUB)) {
            set_cursor(s, s->cursor_idx + ev.delta);
        } else if (ev.type == FXP_IN_TOUCH && ev.action == FXP_TOUCH_DOWN) {
            s->touch_down = 1u;
            s->touch_x = ev.x;
            s->touch_y = ev.y;
        } else if (ev.type == FXP_IN_TOUCH && ev.action == FXP_TOUCH_UP && s->touch_down) {
            s->touch_down = 0u;
            int dx = ev.x - s->touch_x;
            int dy = ev.y - s->touch_y;
            if (dx <= -20 || dx >= 20 || dy <= -20 || dy >= 20)
                continue;
            if (ev.y >= BUTTON_Y && s->touch_y >= BUTTON_Y && ev.x >= 0 &&
                ev.x < FXP_SCREEN_W && ev.x / BUTTON_W == s->touch_x / BUTTON_W)
                press(s, ev.x / BUTTON_W);
            else if (ev.x >= GRAPH_X && ev.x < GRAPH_X + GRAPH_W &&
                     ev.y >= GRAPH_Y && ev.y < GRAPH_Y + GRAPH_H)
                set_cursor(s, ((ev.x - PLOT_L) * (SWR_PTS - 1) + PLOT_W / 2) / (PLOT_W - 1));
        }
    }
}

static struct swr_app *init_app(const struct fxp_v2_ctx *k)
{
    struct swr_app *s = NULL;
    for (size_t i = 0; i < k->mem_count; ++i) {
        const struct fxp_mem_span *span = &k->mem[i];
        if (!span->base || span->bytes < sizeof(*s))
            continue;
        s = span->base;
        if (span->flags & FXP_MEM_FAST_SRAM)
            break;
    }
    if (!s)
        return NULL;
    fxp_rt_memset(s, 0, sizeof(*s));
    s->k = k;
    s->save_task = -1;
    s->center_hz = 14074000u;
    s->span_idx = FXP_SWR_SPAN_100K;
    s->cursor_idx = SWR_MID;
    read_center(s);
    s->last_draw_ms = k->time.now_ms() - DRAW_MS;
    s->dirty = 1u;
    return s;
}

static int swr_main(const struct fxp_v2_ctx *k)
{
    if (!k || k->abi_version != FXP_ABI_VERSION || k->struct_size < sizeof(*k))
        return -1;
    struct swr_app *s = init_app(k);
    if (!s)
        return -1;

    while (!s->done && !k->exit_requested()) {
        k->pump();
        if (k->exit_requested())
            break;
        uint32_t now = k->time.now_ms();
        poll_radio(s, now);
        poll_input(s);
        if (s->done)
            break;
        poll_save(s, 0u);
        if (s->dirty && now - s->last_draw_ms >= DRAW_MS)
            draw(s, now);
        k->rtos.delay_ms(10u);
    }

    if (sweep_active(s))
        close_scan(s, k->time.now_ms(), 1);
    if (s->phase == SWR_CLOSING)
        k->pump();
    poll_save(s, FXP_WAIT_FOREVER);
    return 0;
}

FXP_DECLARE_PLUGIN(swr_main);
