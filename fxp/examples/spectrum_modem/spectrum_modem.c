#include "../../include/fxp_sdk.h"
#include "../../sdk_rt/fxp_sdk_rt.h"
#include "../../sdk_lib/fxp_tlsf.h"

/* FXP V2.0 Reference Plugin (FXP_ABI_VERSION = 0x0200).
 * Demonstrates:
 *  - Linear plugin_main(k) entry owning its loop & clean teardown
 *  - Carve-up of k->mem[] raw physical regions (optional fxp_tlsf + 16 KiB custom stack)
 *  - Custom-stack background DSP task at FXP_PRIO_BG (8) via k->rtos.*
 *  - Lock-free k->time.get_utc_sync() from both UI and background DSP tasks
 *  - True L5 double-buffering via k->gfx.acquire_back() / k->gfx.present()
 *  - Direct k->audio.rx_read / tx_write DMA rings and direct k->fs.* SD access
 */

enum {
    WF_W       = 232,
    WF_ROWS    = 96,
    NUM_BINS   = 48,
    STACK_BYTES = 16u * 1024u,
};

struct spectrum_state {
    const struct fxp_v2_ctx *k;
    struct fxp_tlsf_pool pool;

    int      rx_flg;
    int      lock_sem;
    int      worker_h;
    volatile int stop_req;

    float    goertzel_coeff[NUM_BINS];
    float    goertzel_pwr[NUM_BINS];
    int16_t  rx_pcm[1024];
    float    pcm_f[512];
    uint8_t  wf_rows[WF_ROWS][WF_W];
    uint16_t wf_lut[256];

    uint16_t mark_hz;
    uint16_t peak_hz;
    uint16_t snr_db;
    uint16_t af_pct;
    uint32_t rx_frames;
    uint32_t bg_utc_ok;
    uint32_t tx_start_ms;
    float    tx_phase;
    uint8_t  tx_active;
    uint8_t  fast_step;
    uint8_t  band_idx;
    char     last_macro[48];
};

static void build_wf_lut(uint16_t lut[256])
{
    for (unsigned v = 0u; v < 256u; ++v) {
        if (v < 64u) lut[v] = FXP_RGB565(0u, v / 2u, v * 3u);
        else if (v < 140u) lut[v] = FXP_RGB565((v - 64u) * 2u, 120u + (v - 64u), 240u - (v - 64u));
        else if (v < 210u) lut[v] = FXP_RGB565(255u, 255u - (v - 140u) * 2u, 20u);
        else lut[v] = FXP_RGB565(255u, 255u, 255u);
    }
}

static void process_rx_block(struct spectrum_state *s, const int16_t *pcm, size_t count)
{
    const struct fxp_v2_ctx *k = s->k;
    if (count < 128u)
        return;

    struct fxp_time_sync ts;
    if (k->time.get_utc_sync(&ts) == 0 && ts.utc_us > 0ull)
        __atomic_fetch_add(&s->bg_utc_ok, 1u, __ATOMIC_RELAXED);

    int32_t peak_abs = 0;
    size_t n = count > 512u ? 512u : count;
    for (size_t i = 0u; i < n; ++i) {
        int32_t a = pcm[i] < 0 ? -pcm[i] : pcm[i];
        if (a > peak_abs) peak_abs = a;
        s->pcm_f[i] = (float)pcm[i];
    }
    int af = (int)(peak_abs * 100 / 24000);
    if (af > 100) af = 100;

    k->dsp.goertzel_bank_f32(s->pcm_f, n, s->goertzel_coeff, s->goertzel_pwr, NUM_BINS);

    float max_mag = 1.0f;
    float sum_mag = 0.0f;
    int best_bin = 0;
    for (int b = 0; b < NUM_BINS; ++b) {
        float pwr = s->goertzel_pwr[b];
        if (pwr < 0.0f) pwr = 0.0f;
        sum_mag += pwr;
        if (pwr > max_mag) {
            max_mag = pwr;
            best_bin = b;
        }
    }

    int peak_hz = 300 + best_bin * 2400 / (NUM_BINS - 1);
    float avg = sum_mag / (float)NUM_BINS;
    int snr_db = (avg > 1.0f) ? (int)(4.0f * (max_mag / avg)) : 0;
    if (snr_db > 30) snr_db = 30;

    k->rtos.sem_wait(s->lock_sem, FXP_WAIT_FOREVER);
    for (int y = WF_ROWS - 1; y > 0; --y)
        fxp_rt_memcpy(s->wf_rows[y], s->wf_rows[y - 1], WF_W);
    for (int x = 0; x < WF_W; ++x) {
        int bi = (x * (NUM_BINS - 1)) / (WF_W - 1);
        float norm = s->goertzel_pwr[bi] / max_mag;
        int lv = (int)(norm * 245.0f);
        if (lv < 0) lv = 0;
        if (lv > 255) lv = 255;
        s->wf_rows[0][x] = (uint8_t)lv;
    }
    s->af_pct = (uint16_t)af;
    s->peak_hz = (uint16_t)peak_hz;
    s->snr_db = (uint16_t)snr_db;
    s->rx_frames++;
    k->rtos.sem_signal(s->lock_sem);
}

static void bg_dsp_worker(void *arg)
{
    struct spectrum_state *s = (struct spectrum_state *)arg;
    const struct fxp_v2_ctx *k = s->k;
    while (!__atomic_load_n(&s->stop_req, __ATOMIC_ACQUIRE)) {
        uint32_t ptn = 0u;
        k->rtos.flg_wait(s->rx_flg, 3u, FXP_FLG_WAIT_OR | FXP_FLG_WAIT_CLR, &ptn, 50u);
        if (__atomic_load_n(&s->stop_req, __ATOMIC_ACQUIRE))
            break;
        for (;;) {
            size_t got = k->audio.rx_read(s->rx_pcm, 1024u, NULL, NULL);
            if (got == 0u)
                break;
            process_rx_block(s, s->rx_pcm, got);
        }
    }
}

static void feed_tx_if_active(struct spectrum_state *s, uint32_t now_ms)
{
    const struct fxp_v2_ctx *k = s->k;
    if (!s->tx_active)
        return;
    if ((uint32_t)(now_ms - s->tx_start_ms) >= 2000u) {
        k->audio.tx_end();
        s->tx_active = 0u;
        return;
    }
    size_t sp = k->audio.tx_space();
    if (sp >= 256u) {
        int16_t buf[512];
        size_t chunk = sp > 512u ? 512u : sp;
        const float two_pi = 6.28318530718f;
        const float dphi = two_pi * (float)s->mark_hz / 16000.0f;
        float ph = s->tx_phase;
        for (size_t i = 0u; i < chunk; ++i) {
            buf[i] = (int16_t)(k->dsp.fast_sinf(ph) * 9600.0f);
            ph += dphi;
            if (ph >= two_pi) ph -= two_pi;
        }
        s->tx_phase = ph;
        k->audio.tx_write(buf, chunk);
    }
}

static void draw_frame(struct spectrum_state *s)
{
    const struct fxp_v2_ctx *k = s->k;
    struct fxp_fb_buf fb;
    if (k->gfx.acquire_back(&fb, 1) != 0)
        return;

    struct fxp_surface *dst = &fb.surf;
    k->gfx.fill_rect(dst, 0, 0, FXP_SCREEN_W, FXP_SCREEN_H, FXP_COL_BG);

    /* TopBar */
    struct fxp_radio_state rs;
    struct fxp_time_sync ts;
    struct fxp_datetime dt;
    k->radio.get_state(&rs);
    k->time.get_utc_sync(&ts);
    fxp_utc_us_to_datetime(&ts, &dt);

    k->gfx.fill_rect(dst, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H, FXP_COL_TOPBAR);
    k->gfx.fill_rect(dst, 8, 6, 40, 24, rs.is_tx ? FXP_COL_RED : FXP_COL_GREEN);
    k->gfx.text(dst, 18, 11, rs.is_tx ? "TX" : "RX", 14u, FXP_COL_BLACK, 0u, FXP_GFX_TRANSPARENT);

    char fbuf[24];
    uint32_t mhz = (uint32_t)(rs.vfo_a_hz / 1000000ull);
    uint32_t khz = (uint32_t)((rs.vfo_a_hz / 1000ull) % 1000ull);
    uint32_t hz  = (uint32_t)(rs.vfo_a_hz % 1000ull);
    fxp_rt_snprintf(fbuf, sizeof(fbuf), "%u.%03u.%03u", (unsigned)mhz, (unsigned)khz, (unsigned)hz);
    k->gfx.text(dst, 56, 6, fbuf, 24u, FXP_COL_TEXT, FXP_COL_TOPBAR, FXP_GFX_TRANSPARENT);
    k->gfx.text(dst, 430, 11, "SPECTRUM V2.0 (EXO)", 14u, FXP_COL_ACCENT, FXP_COL_TOPBAR, FXP_GFX_TRANSPARENT);

    char clk[16];
    fxp_rt_snprintf(clk, sizeof(clk), "%02u:%02u:%02uZ", (unsigned)dt.hour, (unsigned)dt.min, (unsigned)dt.sec);
    k->gfx.text(dst, 712, 11, clk, 14u, FXP_COL_TEXT, FXP_COL_TOPBAR, FXP_GFX_TRANSPARENT);

    /* Waterfall + Spectrum Card */
    const int cx = 16, cy = 48, cw = 520, ch = 368, spec_h = 110;
    k->gfx.round_card(dst, cx, cy, cw, ch, 6, FXP_COL_PANEL, FXP_COL_PANEL, FXP_COL_BORDER, 0);
    k->gfx.fill_rect(dst, cx + 10, cy + 28, cw - 20, ch - 38, FXP_COL_BLACK);

    int gx = cx + 10, gy = cy + 28, gw = cw - 20, gh = ch - 38;
    int cursor_x = ((int)s->mark_hz - 300) * (gw - 1) / 2400;
    if (cursor_x < 0) cursor_x = 0;
    if (cursor_x >= gw) cursor_x = gw - 1;

    k->rtos.sem_wait(s->lock_sem, FXP_WAIT_FOREVER);
    float prev_x = (float)gx;
    float prev_y = (float)(gy + spec_h - 4);
    for (int x = 0; x < gw; ++x) {
        int sx = (x * (WF_W - 1)) / (gw - 1);
        int val = s->wf_rows[0][sx];
        float py = (float)(gy + spec_h - 4) - (float)(val * (spec_h - 12)) / 255.0f;
        if (x > 0)
            k->gfx.aa_line(dst, prev_x, prev_y, (float)(gx + x), py, FXP_COL_ACCENT, 255u);
        prev_x = (float)(gx + x);
        prev_y = py;
    }
    int wf_avail = gh - spec_h;
    uint16_t *fb_px = (uint16_t *)dst->pixels;
    for (int r = 0; r < wf_avail; ++r) {
        int sr = (r < WF_ROWS) ? r : (WF_ROWS - 1);
        uint16_t *row_dst = fb_px + (size_t)(gy + spec_h + r) * dst->stride_px + gx;
        k->dsp.lut_blit_i8_to_565(s->wf_rows[sr], row_dst, s->wf_lut, WF_W, (size_t)gw);
    }
    uint16_t peak_hz = s->peak_hz;
    uint16_t snr_db = s->snr_db;
    uint16_t af_pct = s->af_pct;
    uint32_t frames = s->rx_frames;
    k->rtos.sem_signal(s->lock_sem);

    k->gfx.line(dst, gx + cursor_x, gy, gx + cursor_x, gy + gh - 1, FXP_COL_FOCUS);
    k->gfx.text(dst, cx + 12, cy + 8, "AF SPECTRUM & WATERFALL (300 - 2700 Hz)", 14u,
                FXP_COL_ACCENT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);

    /* Right Telemetry Panel */
    const int rx = 548, rw = 236;
    k->gfx.round_card(dst, rx, cy, rw, ch, 6, FXP_COL_PANEL, FXP_COL_PANEL, FXP_COL_BORDER, 0);
    char line[32];
    fxp_rt_snprintf(line, sizeof(line), "PEAK: %u Hz", (unsigned)peak_hz);
    k->gfx.text(dst, rx + 14, cy + 28, line, 24u, FXP_COL_FOCUS, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
    fxp_rt_snprintf(line, sizeof(line), "SNR : %u dB", (unsigned)snr_db);
    k->gfx.text(dst, rx + 14, cy + 68, line, 14u, FXP_COL_GREEN, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
    fxp_rt_snprintf(line, sizeof(line), "MARK: %u Hz", (unsigned)s->mark_hz);
    k->gfx.text(dst, rx + 14, cy + 94, line, 14u, FXP_COL_TEXT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
    fxp_rt_snprintf(line, sizeof(line), "AF  : %u %%", (unsigned)af_pct);
    k->gfx.text(dst, rx + 14, cy + 120, line, 14u, FXP_COL_TEXT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
    fxp_rt_snprintf(line, sizeof(line), "RX# : %u", (unsigned)frames);
    k->gfx.text(dst, rx + 14, cy + 146, line, 14u, FXP_COL_MUTED, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
    fxp_rt_snprintf(line, sizeof(line), "MEM : %u spans", (unsigned)k->mem_count);
    k->gfx.text(dst, rx + 14, cy + 172, line, 14u, FXP_COL_MUTED, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
    k->gfx.text(dst, rx + 14, cy + 206, s->last_macro, 14u, FXP_COL_AMBER, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);

    /* SoftBar */
    k->gfx.fill_rect(dst, 0, FXP_SOFTBAR_Y, FXP_SCREEN_W, FXP_SOFTBAR_H, FXP_COL_TOPBAR);
    static const char *const sk[4] = { "BACK", "BAND QSY", "TX TEST", "STEP" };
    for (int i = 0; i < 4; ++i) {
        int bx = i * (FXP_SCREEN_W / 6) + 3;
        int bw = (FXP_SCREEN_W / 6) - 6;
        uint16_t bg = (i == 2 && s->tx_active) ? FXP_COL_RED : FXP_COL_PANEL_ALT;
        k->gfx.round_card(dst, bx, FXP_SOFTBAR_Y + 5, bw, FXP_SOFTBAR_H - 10, 4, bg, bg, FXP_COL_BORDER, 0);
        k->gfx.text(dst, bx + 18, FXP_SOFTBAR_Y + 17, sk[i], 14u, FXP_COL_TEXT, bg, FXP_GFX_TRANSPARENT);
    }

    k->gfx.present();
}

static void toggle_tx(struct spectrum_state *s)
{
    const struct fxp_v2_ctx *k = s->k;
    if (s->tx_active) {
        k->audio.tx_end();
        s->tx_active = 0u;
        return;
    }
    if (!k->audio.tx_available()) {
        k->input.beep(3u);
        return;
    }
    struct fxp_tx_params p = {0};
    p.max_lease_ms = 3000u;
    p.ptt_lead_ms = 30u;
    if (k->audio.tx_start(&p, 0, 0u) == 0) {
        s->tx_active = 1u;
        s->tx_phase = 0.0f;
        s->tx_start_ms = k->time.now_ms();
        k->input.beep(2u);
    }
}

static int spectrum_main(const struct fxp_v2_ctx *k)
{
    if (!k || k->abi_version != FXP_ABI_VERSION || k->mem_count == 0u || !k->mem)
        return -1;

    /* Initialize TLSF across all free physical regions provided by the V2 exokernel */
    struct fxp_tlsf_pool pool;
    size_t primary_idx = 0u;
    for (size_t i = 0u; i < k->mem_count; ++i) {
        if (k->mem[i].flags & FXP_MEM_FAST_SRAM) {
            primary_idx = i;
            break;
        }
    }
    if (fxp_tlsf_init(&pool, k->mem[primary_idx].base, k->mem[primary_idx].bytes) != 0)
        return -1;
    for (size_t i = 0u; i < k->mem_count; ++i) {
        if (i != primary_idx)
            fxp_tlsf_add_region(&pool, k->mem[i].base, k->mem[i].bytes);
    }

    struct spectrum_state *s = (struct spectrum_state *)fxp_tlsf_alloc(&pool, sizeof(*s), 32u);
    void *bg_stack = fxp_tlsf_alloc(&pool, STACK_BYTES, 16u);
    if (!s || !bg_stack)
        return -1;
    fxp_rt_memset(s, 0, sizeof(*s));
    s->k = k;
    s->pool = pool;
    s->mark_hz = 1500u;
    build_wf_lut(s->wf_lut);

    const float two_pi = 6.28318530f;
    for (int b = 0; b < NUM_BINS; ++b) {
        float freq = 300.0f + (float)b * (2400.0f / (NUM_BINS - 1));
        float w = two_pi * freq / 16000.0f;
        s->goertzel_coeff[b] = 2.0f * k->dsp.fast_cosf(w);
    }

    /* Direct FatFs check via k->fs */
    fxp_rt_strlcpy(s->last_macro, "CQ DE FTX-1 V2", sizeof(s->last_macro));
    fxp_file_t *mf = k->fs.fopen("I:\\FTX-1\\PLUGINS\\DATA\\specmodem\\macros.txt", "wb");
    if (mf) {
        static const char def[] = "CQ DE BG5XYZ V2\n";
        k->fs.fwrite(def, sizeof(def) - 1u, mf);
        k->fs.fclose(mf);
    }

    s->rx_flg = k->rtos.flg_create();
    s->lock_sem = k->rtos.sem_create(1, 1);
    s->worker_h = k->rtos.task_create(bg_dsp_worker, s, bg_stack, STACK_BYTES, FXP_PRIO_BG, "spec-dsp");

    /* Forward S-DX & PWR_LOCK to stock radio */
    k->input.set_key_passthrough(FXP_KEY_SDX, 1);
    k->input.set_key_passthrough(FXP_KEY_PWR_LOCK, 1);

    k->audio.set_sample_rate(16000u);
    k->audio.rx_enable(1, s->rx_flg, 1u);

    draw_frame(s);
    int run = 1;
    uint32_t last_draw_ms = k->time.now_ms();
    uint32_t last_rx_seen = 0u;

    while (run && !k->exit_requested()) {
        k->pump();

        /* Fallback drain in case VM/host runs without separate worker wakeup */
        if (s->worker_h < 0) {
            size_t got = k->audio.rx_read(s->rx_pcm, 1024u, NULL, NULL);
            if (got) process_rx_block(s, s->rx_pcm, got);
        }

        int need_draw = 0;
        struct fxp_input_event ev;
        while (k->input.poll(&ev)) {
            if (ev.type == FXP_IN_KEY && ev.action == FXP_KEY_PRESS) {
                if (ev.code == FXP_KEY_BACK) {
                    run = 0;
                    break;
                } else if (ev.code == FXP_KEY_BAND) {
                    static const uint64_t digi_freqs[] = { 7074000ull, 10136000ull, 14070000ull, 21070000ull };
                    s->band_idx = (uint8_t)((s->band_idx + 1u) & 3u);
                    fxp_cat_set_freq_hz(k, 0, digi_freqs[s->band_idx]);
                    k->input.beep(1u);
                    need_draw = 1;
                } else if (ev.code == FXP_KEY_FAST) {
                    s->fast_step = (uint8_t)!s->fast_step;
                    need_draw = 1;
                }
            } else if (ev.type == FXP_IN_DIAL && (ev.code == FXP_DIAL_MAIN || ev.code == FXP_DIAL_SUB)) {
                int hz = (int)s->mark_hz + (int)ev.delta * (s->fast_step ? 50 : 10);
                if (hz < 300) hz = 300;
                if (hz > 2700) hz = 2700;
                s->mark_hz = (uint16_t)hz;
                need_draw = 1;
            } else if (ev.type == FXP_IN_TOUCH && ev.action == FXP_TOUCH_DOWN) {
                if (ev.y >= FXP_SOFTBAR_Y) {
                    int sl = ev.x / (FXP_SCREEN_W / 6);
                    if (sl == 0) { run = 0; break; }
                    else if (sl == 1) {
                        static const uint64_t digi_freqs[] = { 7074000ull, 10136000ull, 14070000ull, 21070000ull };
                        s->band_idx = (uint8_t)((s->band_idx + 1u) & 3u);
                        fxp_cat_set_freq_hz(k, 0, digi_freqs[s->band_idx]);
                    } else if (sl == 2) {
                        toggle_tx(s);
                    } else if (sl == 3) {
                        s->fast_step = (uint8_t)!s->fast_step;
                    }
                    need_draw = 1;
                } else if (ev.x >= 26 && ev.x < 526 && ev.y >= 76 && ev.y < 406) {
                    int hz = 300 + ((ev.x - 26) * 2400) / 499;
                    hz = ((hz + 25) / 50) * 50;
                    if (hz < 300) hz = 300;
                    if (hz > 2700) hz = 2700;
                    s->mark_hz = (uint16_t)hz;
                    need_draw = 1;
                }
            }
        }

        uint32_t now = k->time.now_ms();
        feed_tx_if_active(s, now);

        uint32_t rx_now = s->rx_frames;
        if (rx_now != last_rx_seen || (uint32_t)(now - last_draw_ms) >= 250u) {
            last_rx_seen = rx_now;
            need_draw = 1;
        }
        if (need_draw && run) {
            draw_frame(s);
            last_draw_ms = now;
        }
        if (run)
            k->rtos.delay_ms(16u);
    }

    /* Clean self-teardown */
    k->audio.rx_enable(0, 0, 0u);
    if (s->tx_active)
        k->audio.tx_abort();
    __atomic_store_n(&s->stop_req, 1, __ATOMIC_RELEASE);
    if (s->rx_flg > 0)
        k->rtos.flg_set(s->rx_flg, 2u);
    if (s->worker_h >= 0)
        k->rtos.task_join(s->worker_h, 500u);
    if (s->rx_flg > 0)
        k->rtos.flg_delete(s->rx_flg);
    if (s->lock_sem > 0)
        k->rtos.sem_delete(s->lock_sem);
    return 0;
}

FXP_DECLARE_PLUGIN(spectrum_main);
