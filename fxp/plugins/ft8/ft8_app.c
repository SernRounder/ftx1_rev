#include "ft8_app.h"
#include "js8_codec.h"

const struct fxp_v2_ctx *K = NULL;
struct ft8_app *S = NULL;

const struct ft8_mode_spec ft8_modes[MODE_COUNT] = {
    [MODE_FT8] = { "FT8", FT8_PERIOD_MS, 13950, 500, FT8_SYMBOL_SAMPLES, FT8_TX_SYMBOLS },
    [MODE_FT4] = { "FT4",          7500,  6000, 452,                384, FT8_MAX_TX_SYMBOLS },
    [MODE_JS8] = { "JS8",         15000, 14000, 500, FT8_SYMBOL_SAMPLES, FT8_TX_SYMBOLS },
};

struct ft8_band_def { uint64_t hz; const char *label; };
static const struct ft8_band_def BANDS[MODE_COUNT][10] = {
  [MODE_FT8] = {
    { 1840000ull,  "160m 1.840" },
    { 3573000ull,  "80m 3.573"  },
    { 7074000ull,  "40m 7.074"  },
    { 10136000ull, "30m 10.136" },
    { 14074000ull, "20m 14.074" },
    { 18100000ull, "17m 18.100" },
    { 21074000ull, "15m 21.074" },
    { 24915000ull, "12m 24.915" },
    { 28074000ull, "10m 28.074" },
    { 50313000ull, "6m 50.313"  },
  },
  [MODE_FT4] = {
    { 0,           ""            },
    { 3575000ull,  "80m 3.575"   },
    { 7047500ull,  "40m 7.0475"  },
    { 10140000ull, "30m 10.140"  },
    { 14080000ull, "20m 14.080"  },
    { 18104000ull, "17m 18.104"  },
    { 21140000ull, "15m 21.140"  },
    { 24919000ull, "12m 24.919"  },
    { 28180000ull, "10m 28.180"  },
    { 50318000ull, "6m 50.318"   },
  },
  [MODE_JS8] = {
    { 1843500ull,  "160m 1.8435" },
    { 3578000ull,  "80m 3.578"   },
    { 7078000ull,  "40m 7.078"   },
    { 10130000ull, "30m 10.130"  },
    { 14078000ull, "20m 14.078"  },
    { 18104000ull, "17m 18.104"  },
    { 21078000ull, "15m 21.078"  },
    { 24922000ull, "12m 24.922"  },
    { 28078000ull, "10m 28.078"  },
    { 50318000ull, "6m 50.318"   },
  },
};

#ifdef FT8_SIM_TEST
enum { FT8_SIM_TX_CAP = 131072u };
static int16_t  g_sim_tx_pcm[FT8_SIM_TX_CAP];
static size_t   g_sim_tx_count = 0u;
static uint32_t g_sim_sample_rate = 0u;
static uint16_t g_sim_filter_hz = 0u;
#endif

void *ft8_mem_alloc_fast(size_t bytes, size_t align)
{
    if (!S) return NULL;
    void *p = NULL;
    if (S->has_fast_pool)
        p = fxp_tlsf_alloc(&S->fast_pool, bytes, align);
    if (!p)
        p = fxp_tlsf_alloc(&S->bulk_pool, bytes, align);
    return p;
}

void *ft8_mem_alloc_bulk(size_t bytes, size_t align)
{
    if (!S) return NULL;
    void *p = fxp_tlsf_alloc(&S->bulk_pool, bytes, align);
    if (!p && S->has_fast_pool)
        p = fxp_tlsf_alloc(&S->fast_pool, bytes, align);
    return p;
}

static char *put_str(char *p, const char *s)
{
    while (*s) *p++ = *s++;
    *p = '\0';
    return p;
}

static void init_default_cfg(struct ft8_config *c)
{
    fxp_rt_memset(c, 0, sizeof(*c));
    c->magic = FT8_APP_MAGIC;
    c->tx_offset_hz = FT8_TX_DEFAULT_HZ;
    c->auto_qso = 1u;
    c->retries = 5u;
    c->cq_rounds = 4;
    c->end_with_rr73 = 1u;
    c->deep_decode = 1u;
    c->full_target_mode = 0u; /* 0=NEW CALL, 1=NEW GRID */
    c->full_chase_rr73 = 1u;
    c->full_auto_cq = 1u;
    fxp_rt_strlcpy(c->my_call, "N0CALL", sizeof(c->my_call));
    fxp_rt_strlcpy(c->my_grid, "PM01", sizeof(c->my_grid));
    fxp_rt_strlcpy(c->free_text, "73 GL", sizeof(c->free_text));
}

void ft8_app_toast(const char *msg, uint32_t duration_ms)
{
    if (!K || !S || !msg)
        return;
    fxp_rt_strlcpy(S->toast_msg, msg, sizeof(S->toast_msg));
    S->toast_until_ms = K->time.now_ms() + duration_ms;
    S->ui_dirty = 1u;
}

void ft8_app_get_band_def(unsigned idx, uint64_t *out_hz, const char **out_label)
{
    if (idx >= 10u) idx = 4u;
    const struct ft8_band_def *band = &BANDS[S->mode][idx];
    if (out_hz) *out_hz = band->hz;
    if (out_label) *out_label = band->label;
}

void ft8_app_band_label(uint64_t hz, char *out, size_t cap)
{
    for (unsigned i = 0u; i < 10u; ++i) {
        const struct ft8_band_def *band = &BANDS[S->mode][i];
        if (band->hz && hz >= band->hz - 5000ull && hz <= band->hz + 5000ull) {
            fxp_rt_strlcpy(out, band->label, cap);
            return;
        }
    }
    uint32_t khz = (uint32_t)(hz / 1000ull);
    fxp_rt_snprintf(out, cap, "%u.%03u", (unsigned)(khz / 1000u), (unsigned)(khz % 1000u));
}

void ft8_app_get_utc_adjusted(struct fxp_datetime *out, int tz_min)
{
    struct fxp_time_sync ts;
    fxp_rt_memset(&ts, 0, sizeof(ts));
    if (K) K->time.get_utc_sync(&ts);
    ts.utc_us += (uint64_t)((int64_t)tz_min * 60000000ll);
    fxp_utc_us_to_datetime(&ts, out);
}

static void format_signed_rst(int8_t snr, char *out, size_t cap)
{
    char buf[8];
    char *p = buf;
    *p++ = (snr >= 0) ? '+' : '-';
    int a = (snr < 0) ? -snr : snr;
    *p++ = (char)('0' + (a / 10) % 10);
    *p++ = (char)('0' + a % 10);
    *p = '\0';
    fxp_rt_strlcpy(out, buf, cap);
}

int ft8_app_build_std_msg(unsigned idx, char *out, size_t cap)
{
    const char *dx = S->dx_call[0] ? S->dx_call : "CQ";
    const char *my = S->cfg.my_call[0] ? S->cfg.my_call : "N0CALL";
    const char *gr = S->cfg.my_grid[0] ? S->cfg.my_grid : "PM01";
    char buf[FT8_MESSAGE_CHARS];
    char *p = buf;
    if (idx == FT8_TX_CQ) {
        p = put_str(p, "CQ "); p = put_str(p, my); *p++ = ' '; put_str(p, gr);
    } else if (idx == FT8_TX_FREE) {
        fxp_rt_strlcpy(out, S->mode == MODE_JS8 ? S->js8_text : S->cfg.free_text, cap);
        return 0;
    } else {
        p = put_str(p, dx); *p++ = ' '; p = put_str(p, my); *p++ = ' ';
        if (idx == FT8_TX_1) put_str(p, gr);
        else if (idx == FT8_TX_2) {
            char rbuf[8];
            format_signed_rst((int8_t)(S->tx_report - FT8_REPORT_BIAS), rbuf, sizeof(rbuf));
            put_str(p, rbuf);
        } else if (idx == FT8_TX_3) {
            char rbuf[8];
            format_signed_rst((int8_t)(S->tx_report - FT8_REPORT_BIAS), rbuf, sizeof(rbuf));
            *p++ = 'R';
            put_str(p, rbuf);
        } else if (idx == FT8_TX_4) {
            put_str(p, S->cfg.end_with_rr73 ? "RR73" : "RRR");
        } else {
            put_str(p, "73");
        }
    }
    fxp_rt_strlcpy(out, buf, cap);
    return 0;
}

static void stamp_col_slot_start(uint64_t slot);

static void ft8_resync_slot_after_clock_change(void)
{
    struct fxp_time_sync ts = {0};
    K->time.get_utc_sync(&ts);
    uint64_t now_ms = ts.utc_us / 1000u;
    unsigned period = ft8_modes[S->mode].period_ms;
    S->last_slot = now_ms / period;
    S->slot_elapsed_ms = (uint16_t)(now_ms % period);
    S->rtc_prev_sec = (int)(now_ms / 1000u % 60u);
    S->slot_parity = (uint8_t)(S->last_slot & 1u);
    S->slot_sealed = 0u;
    ft8_dsp_begin_slot(S->dsp, ft8_loc_parse(S->cfg.my_grid), S->mode);
    stamp_col_slot_start(S->last_slot);
}

static void ft8_align_cancel(int show_toast)
{
    __atomic_store_n(&S->align_active, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&S->align_edge_ready, 0u, __ATOMIC_RELEASE);
    S->align_cand_active = 0u;
    if (S->align_state == ALIGN_WAIT) {
        S->align_state = ALIGN_IDLE;
        if (show_toast)
            ft8_app_toast("AUTO ALIGN CANCELLED", 1200u);
        S->ui_dirty = 1u;
    }
}

void ft8_app_align_toggle(void)
{
    if (S->align_state == ALIGN_WAIT) {
        ft8_align_cancel(1);
        return;
    }
    S->align_win_energy = 0ull;
    S->align_win_samples = 0u;
    S->align_win_count = 0u;
    S->align_prev_pwr = 0u;
    S->align_older_pwr = 0u;
    S->align_cand_active = 0u;
    S->align_cand_rising = 0u;
    S->align_last_rem_s = -1;
    __atomic_store_n(&S->align_edge_ready, 0u, __ATOMIC_RELEASE);
    S->align_start_ms = K->time.now_ms();
    S->align_state = ALIGN_WAIT;
    __atomic_store_n(&S->align_active, 1u, __ATOMIC_RELEASE);
    ft8_app_toast("AUTO ALIGN: LISTENING", 1400u);
    S->ui_dirty = 1u;
}

void ft8_app_select_mode(enum ft8_mode mode)
{
    if (mode >= MODE_COUNT || mode == S->mode)
        return;
    if (S->tx_phase != FT8_TX_IDLE) {
        ft8_app_toast("HALT TX TO CHANGE MODE", 1400u);
        return;
    }
    if (ft8_dsp_worker_busy(S->dsp)) {
        ft8_app_toast("WAIT FOR DECODER", 1000u);
        return;
    }
    ft8_align_cancel(0);
    ft8_dsp_clear_results(S->dsp);
    S->mode = (uint8_t)mode;
    S->slot_total[0] = S->slot_total[1] = 0u;
    S->slot_last_start[0] = S->slot_last_start[1] = 0u;
    S->slot_last_count[0] = S->slot_last_count[1] = 0u;
    S->slot_scroll[0] = S->slot_scroll[1] = 0;
    S->slot_follow[0] = S->slot_follow[1] = 1u;
    S->active_job_slot = 0ull;
    S->wide_count = S->has_avg_dt = 0u;
    S->wide_scroll = 0;
    S->wide_follow = 1u;
    S->focus_col = 0u;
    S->focus_row = -1;
    S->js8_detail[0] = '\0';
    S->dx_call[0] = S->dx_grid[0] = S->pending_call[0] = S->tx_text[0] = '\0';
    S->tx_selection = mode == MODE_JS8 ? FT8_TX_FREE : FT8_TX_CQ;
    S->deep_decode = (mode == MODE_FT8) ? S->cfg.deep_decode : 0u;
    S->auto_state = AUTO_OFF;
    S->auto_tries = 0u;
    S->auto_final_tx = 0u;
    S->auto_log_on_done = 0u;
    S->full_enabled = 0u;
    S->full_count = 0u;
    S->full_cq_left = 0;
    S->align_state = ALIGN_IDLE;
    S->cur_page = PAGE_OPERATE;
    ft8_resync_slot_after_clock_change();
    S->ui_dirty = 1u;
}

static void ft8_align_feed_pcm(const int16_t *pcm, size_t samples)
{
    const struct ft8_mode_spec *mode = &ft8_modes[S->mode];
    for (size_t i = 0u; i < samples; ++i) {
        int32_t s = pcm[i];
        S->align_win_energy += (uint64_t)(s * s);
        S->align_win_samples++;
        if (S->align_win_samples < FT8_ALIGN_WIN_SAMPLES)
            continue;

        uint32_t power = (uint32_t)(S->align_win_energy / FT8_ALIGN_WIN_SAMPLES);
        S->align_win_energy = 0ull;
        S->align_win_samples = 0u;

        /* Lock-free Seqlock UTC query right on audio plane (accurate to +/-25 ms window) */
        struct fxp_time_sync ts;
        fxp_rt_memset(&ts, 0, sizeof(ts));
        K->time.get_utc_sync(&ts);
        uint64_t event_utc_us = (ts.utc_us >= 50000ull) ? (ts.utc_us - 50000ull) : 0ull;

        if (S->align_cand_active) {
            int held = S->align_cand_rising
                     ? ((power / 2u) > S->align_cand_bg)
                     : (power < (S->align_cand_bg / 2u));
            S->align_cand_active = 0u;
            if (held) {
                S->align_edge_boundary_utc_us = S->align_cand_boundary_utc_us;
                __atomic_store_n(&S->align_edge_ready, 1u, __ATOMIC_RELEASE);
                __atomic_store_n(&S->align_active, 0u, __ATOMIC_RELEASE);
                S->align_older_pwr = S->align_prev_pwr;
                S->align_prev_pwr = power;
                S->align_win_count++;
                return;
            }
        }

        uint32_t prev = S->align_prev_pwr;
        uint32_t older = S->align_older_pwr;
        uint32_t bg = prev ? prev : 1u;
        uint32_t sustained = (prev < older) ? prev : older;
        if (S->align_win_count >= 1u && power >= (FT8_ALIGN_MIN_PWR * 4u) && (power / 4u) > bg) {
            S->align_cand_active = 1u;
            S->align_cand_rising = 1u;
            S->align_cand_bg = bg;
            uint64_t lead_us = (uint64_t)mode->signal_ms * 1000u;
            S->align_cand_boundary_utc_us = event_utc_us >= lead_us ? event_utc_us - lead_us : 0u;
        } else if (S->align_win_count >= 2u && sustained >= (FT8_ALIGN_MIN_PWR * 4u) &&
                   (sustained / 4u) > (power ? power : 1u)) {
            S->align_cand_active = 1u;
            S->align_cand_rising = 0u;
            S->align_cand_bg = sustained;
            unsigned signal_end = mode->signal_ms + mode->symbols * mode->symbol_samples / 8u;
            S->align_cand_boundary_utc_us = event_utc_us + (uint64_t)(mode->period_ms - signal_end) * 1000u;
        }

        S->align_older_pwr = S->align_prev_pwr;
        S->align_prev_pwr = power;
        S->align_win_count++;
    }
}

void ft8_app_save_cfg(int show_toast)
{
    ft8_cfg_save(&S->cfg);
    if (show_toast) ft8_app_toast("FT8 CONFIG SAVED", 1200u);
}

void ft8_app_apply_avg_dt(void)
{
    ft8_align_cancel(0);
    if (!S->has_avg_dt) {
        ft8_app_toast("NO AVG DT YET", 1200u);
        return;
    }
    int32_t adj = (int32_t)(-S->avg_dt_ms);
    K->time.adjust_utc_ms(adj);
    S->cfg.time_offset_ms = (int16_t)(S->cfg.time_offset_ms + adj);
    S->cfg.offset_configured = 1u;
    ft8_resync_slot_after_clock_change();
    ft8_app_toast("UTC SYNC APPLIED", 1200u);
    S->ui_dirty = 1u;
}

void ft8_app_apply_offset_delta(int32_t new_offset_ms)
{
    if (new_offset_ms > 7500) new_offset_ms = 7500;
    if (new_offset_ms < -7500) new_offset_ms = -7500;
    ft8_align_cancel(0);
    K->time.adjust_utc_ms(new_offset_ms - (int32_t)S->cfg.time_offset_ms);
    S->cfg.time_offset_ms = (int16_t)new_offset_ms;
    S->cfg.offset_configured = 1u;
    ft8_resync_slot_after_clock_change();
    S->ui_dirty = 1u;
}

void ft8_app_reset_offset(void)
{
    ft8_align_cancel(0);
    K->time.adjust_utc_ms((int32_t)(-S->cfg.time_offset_ms));
    S->cfg.time_offset_ms = 0;
    S->cfg.offset_configured = 1u;
    ft8_resync_slot_after_clock_change();
    S->ui_dirty = 1u;
}

void ft8_app_reset_defaults(void)
{
    int32_t old_off = (int32_t)S->cfg.time_offset_ms;
    ft8_align_cancel(0);
    if (old_off != 0)
        K->time.adjust_utc_ms(-old_off);
    init_default_cfg(&S->cfg);
    S->deep_decode = (S->mode == MODE_FT8) ? S->cfg.deep_decode : 0u;
    ft8_resync_slot_after_clock_change();
    ft8_app_toast("DEFAULTS RESTORED", 1200u);
    S->ui_dirty = 1u;
}

void ft8_app_select_band(unsigned idx)
{
    if (idx >= 10u || !BANDS[S->mode][idx].hz)
        return;
    if (S->tx_phase != FT8_TX_IDLE) {
        ft8_app_toast("HALT TX TO CHANGE BAND", 1400u);
        return;
    }
    fxp_cat_set_freq_hz(K, 0u, BANDS[S->mode][idx].hz);
    fxp_cat_set_mode(K, 0u, FXP_MODE_DATA_U);
    fxp_cat_set_filter_hz(K, 3000u);
#ifdef FT8_SIM_TEST
    g_sim_filter_hz = 3000u;
#endif
    S->cur_page = PAGE_OPERATE;
    S->ui_dirty = 1u;
}

void ft8_app_toggle_tx_slot(void)
{
    S->cfg.tx_slot ^= 1u;
    S->ui_dirty = 1u;
}

unsigned ft8_app_tx_offset_hz(void)
{
    if (S->mode == MODE_JS8 && S->tx_phase != FT8_TX_IDLE)
        return S->js8_tx_offset_hz;
    return S->cfg.tx_offset_hz;
}

void ft8_app_toggle_view_mode(void)
{
    S->cfg.view_mode ^= 1u;
    S->focus_row = -1;
    S->ui_dirty = 1u;
}

static void finish_tx_stop(void)
{
    int tst = K->audio.tx_state();
    if (tst != FXP_TX_STATE_IDLE)
        K->audio.tx_end();
    if (S->tx_split_active) {
        fxp_cat_set_split_hz(K, 0, S->tx_split_rx_hz);
        S->tx_split_active = 0u;
    }
    __atomic_store_n(&S->tx_phase, FT8_TX_IDLE, __ATOMIC_RELEASE);
    S->ui_dirty = 1u;
}

void ft8_app_halt_tx(void)
{
    S->full_enabled = 0u;
    S->auto_state = AUTO_OFF;
    S->auto_tries = 0u;
    S->auto_final_tx = 0u;
    S->auto_log_on_done = 0u;
    uint8_t phase = __atomic_exchange_n(&S->tx_phase, FT8_TX_IDLE, __ATOMIC_ACQ_REL);
    if (phase == FT8_TX_SENDING || phase == FT8_TX_DRAINING)
        K->audio.tx_abort();
    finish_tx_stop();
}

static void start_tx_transmission(void)
{
    struct fxp_radio_state rs;
    K->radio.get_state(&rs);
    if (S->mode == MODE_JS8) {
        if (S->js8_tx_frame != 0u && rs.vfo_a_hz != S->js8_tx_vfo_hz) {
            finish_tx_stop();
            ft8_app_toast("JS8 TX VFO CHANGED", 1500u);
            return;
        }
        S->js8_tx_vfo_hz = rs.vfo_a_hz;
    }
    if (rs.tx_inhibited || !K->audio.tx_available()) {
        __atomic_store_n(&S->tx_phase, FT8_TX_IDLE, __ATOMIC_RELEASE);
        ft8_app_toast("TX UNAVAILABLE", 1500u);
        return;
    }

    unsigned tx_hz = ft8_app_tx_offset_hz();
    if (tx_hz < FT8_TX_MIN_HZ) tx_hz = FT8_TX_MIN_HZ;
    if (tx_hz > FT8_TX_MAX_HZ) tx_hz = FT8_TX_MAX_HZ;

    /* Fake-It Split keeping TX audio cleanly in [1500, 2000) Hz */
    int32_t d = (int32_t)tx_hz - 1500;
    int32_t q = (d >= 0) ? (d / 500) : ((d - 499) / 500);
    int32_t shift_hz = q * 500;
    uint16_t eff_audio_hz = (uint16_t)(tx_hz - shift_hz);

    if (shift_hz != 0) {
        uint64_t tx_vfo = (uint64_t)((int64_t)rs.vfo_a_hz + (int64_t)shift_hz);
        if (fxp_cat_set_split_hz(K, 1, tx_vfo) != 0) {
            finish_tx_stop();
            ft8_app_toast("TX SPLIT FAILED", 1500u);
            return;
        }
        S->tx_split_rx_hz = rs.vfo_a_hz;
        S->tx_split_active = 1u;
        S->tx_split_seen_ever = 1u;
    } else {
        S->tx_split_active = 0u;
    }

    S->tx_audio_hz = eff_audio_hz;
    S->tx_frame_freq_hz = (uint32_t)(rs.vfo_a_hz / 1000ull);
    S->tx_frame_pwr_dw = rs.tx_power_deciwatts;

    struct fxp_tx_params tp;
    fxp_rt_memset(&tp, 0, sizeof(tp));
    tp.max_lease_ms = ft8_modes[S->mode].symbols * ft8_modes[S->mode].symbol_samples / 8u + 1360u;
    tp.ptt_lead_ms = 20u;
    if (K->audio.tx_start(&tp, S->aud_flg, FT8_AUD_FLG_WAKE) != 0) {
        finish_tx_stop();
        ft8_app_toast("TX START FAILED", 1500u);
        return;
    }

#ifdef FT8_SIM_TEST
    g_sim_tx_count = 0u;
#endif
    const uint8_t *tones = S->mode == MODE_JS8 ? S->js8_tx_tones[S->js8_tx_frame] : S->tx_tones;
    ft8_dsp_tx_start(S->dsp, S->mode, tones, eff_audio_hz);
    S->js8_next_slot = S->last_slot + 1u;
    S->tx_lead_rem = 160u; /* 20 ms lead silence @ 8 kHz */
    S->tx_pcm_size = S->tx_pcm_sent = 0u;
    S->tx_start_ms = K->time.now_ms();
    __atomic_store_n(&S->tx_phase, FT8_TX_SENDING, __ATOMIC_RELEASE);
    if (S->aud_flg > 0)
        K->rtos.flg_set(S->aud_flg, FT8_AUD_FLG_WAKE);
    S->ui_dirty = 1u;
}

static int arm_tx_internal(unsigned sel)
{
    if (sel >= FT8_TX_MESSAGES || S->tx_phase == FT8_TX_SENDING || S->tx_phase == FT8_TX_DRAINING)
        return -1;
    if (S->mode == MODE_JS8 && sel != FT8_TX_FREE)
        return -1;
    char text[FT8_MESSAGE_CHARS];
    ft8_app_build_std_msg(sel, text, sizeof(text));
    if (S->mode == MODE_JS8) {
        uint8_t tones[JS8_TX_FRAMES][FT8_TX_SYMBOLS];
        int count = js8_encode_text(text, tones);
        if (count < 0) {
            ft8_app_toast("ENTER VALID JS8 TEXT", 1500u);
            return -1;
        }
        fxp_rt_memcpy(S->js8_tx_tones, tones, (unsigned)count * FT8_TX_SYMBOLS);
        S->js8_tx_frames = (uint8_t)count;
        S->js8_tx_frame = 0u;
        S->js8_tx_offset_hz = S->cfg.tx_offset_hz;
    } else {
        if (ft8_dsp_tx_encode(S->mode, text, sel == FT8_TX_FREE, S->tx_tones) != 0) {
            ft8_app_toast("INVALID TX MESSAGE", 1500u);
            return -1;
        }
    }
    S->tx_selection = (uint8_t)sel;
    fxp_rt_strlcpy(S->tx_text, text, sizeof(S->tx_text));
    __atomic_store_n(&S->tx_phase, FT8_TX_ARMED, __ATOMIC_RELEASE);
    S->tx_arm_ms = K->time.now_ms();
    S->ui_dirty = 1u;
    return 0;
}

void ft8_app_arm_tx(unsigned sel)
{
    if (arm_tx_internal(sel) != 0)
        return;
    if (S->mode != MODE_JS8 && (S->cfg.auto_qso || S->full_enabled)) {
        S->auto_tries = 0u;
        if (sel == FT8_TX_CQ) {
            S->auto_state = AUTO_CQ;
            S->auto_final_tx = 0u;
            S->auto_log_on_done = 0u;
        } else if (sel <= FT8_TX_5) {
            S->auto_state = AUTO_ACTIVE;
            S->auto_final_tx = (sel == FT8_TX_5 || (sel == FT8_TX_4 && S->cfg.end_with_rr73)) ? 1u : 0u;
            S->auto_log_on_done = (sel == FT8_TX_4 && S->cfg.end_with_rr73) ? 1u : 0u;
            if (S->dx_call[0] && fxp_rt_strcmp(S->pending_call, S->dx_call) != 0) {
                fxp_rt_strlcpy(S->pending_call, S->dx_call, sizeof(S->pending_call));
                fxp_rt_strlcpy(S->pending_grid, S->dx_grid, sizeof(S->pending_grid));
                format_signed_rst((int8_t)(S->tx_report - FT8_REPORT_BIAS),
                                  S->pending_rst_sent, sizeof(S->pending_rst_sent));
                S->pending_rst_rcvd[0] = '\0';
            }
        } else {
            S->auto_state = AUTO_OFF;
            S->auto_final_tx = 0u;
            S->auto_log_on_done = 0u;
        }
    }
}

enum rx_extra_kind {
    RX_EXTRA_NONE = 0,
    RX_EXTRA_GRID,
    RX_EXTRA_REPORT,
    RX_EXTRA_R_REPORT,
    RX_EXTRA_RR73,
    RX_EXTRA_RRR,
    RX_EXTRA_73,
};

static void extract_token_at(const char *s, size_t off, char *out, size_t cap)
{
    size_t i = 0u;
    if (!out || !cap)
        return;
    if (s) {
        const char *p = s + off;
        while (*p && *p != ' ' && i + 1u < cap)
            out[i++] = *p++;
    }
    out[i] = '\0';
}

static void extract_extra_token(const struct ft8_rx_row *r, char *out, size_t cap)
{
    if (!out || !cap)
        return;
    out[0] = '\0';
    if (!r)
        return;
    const char *p = r->text + r->sender;
    while (*p && *p != ' ')
        p++;
    while (*p == ' ')
        p++;
    size_t i = 0u;
    while (*p && *p != ' ' && i + 1u < cap)
        out[i++] = *p++;
    out[i] = '\0';
}

static enum rx_extra_kind classify_extra(const struct ft8_rx_row *r, const char *extra)
{
    if (!extra || !extra[0])
        return RX_EXTRA_NONE;
    if (fxp_rt_strcmp(extra, "RR73") == 0)
        return RX_EXTRA_RR73;
    if (fxp_rt_strcmp(extra, "RRR") == 0 || fxp_rt_strcmp(extra, "RR") == 0)
        return RX_EXTRA_RRR;
    if (fxp_rt_strcmp(extra, "73") == 0)
        return RX_EXTRA_73;
    if (extra[0] == 'R' && (extra[1] == '+' || extra[1] == '-') &&
        extra[2] >= '0' && extra[2] <= '9')
        return RX_EXTRA_R_REPORT;
    if ((extra[0] == '+' || extra[0] == '-') && extra[1] >= '0' && extra[1] <= '9')
        return RX_EXTRA_REPORT;
    if (r && r->grid[0])
        return RX_EXTRA_GRID;
    return RX_EXTRA_NONE;
}

static int row_is_addressed_to_me(const struct ft8_rx_row *r)
{
    if (!r || r->is_sep || r->is_cq || !S->cfg.my_call[0])
        return 0;
    char rcp[14], snd[14];
    extract_token_at(r->text, r->recipient, rcp, sizeof(rcp));
    extract_token_at(r->text, r->sender, snd, sizeof(snd));
    return (fxp_rt_strcmp(rcp, S->cfg.my_call) == 0 &&
            snd[0] && fxp_rt_strcmp(snd, S->cfg.my_call) != 0);
}

static void log_pending_qso_now(uint64_t freq_hz, uint16_t pwr_dw, const char *fallback_grid)
{
    if (!S->pending_call[0])
        return;
    const char *g = S->dx_grid[0] ? S->dx_grid : (S->pending_grid[0] ? S->pending_grid : fallback_grid);
    ft8_log_record_qso(S->pending_call, g ? g : "", freq_hz,
                       S->pending_rst_sent, S->pending_rst_rcvd, pwr_dw, S->cfg.my_grid);
    S->pending_call[0] = '\0';
    S->pending_grid[0] = '\0';
}

static void skip_list_add(const char *call)
{
    if (!call || !call[0])
        return;
    uint64_t until = S->last_slot + 20ull;
    for (unsigned i = 0u; i < 16u; ++i) {
        if (S->skip_calls[i][0] && fxp_rt_strcmp(S->skip_calls[i], call) == 0) {
            S->skip_until_slot[i] = until;
            return;
        }
    }
    unsigned idx = S->skip_wr % 16u;
    fxp_rt_strlcpy(S->skip_calls[idx], call, sizeof(S->skip_calls[idx]));
    S->skip_until_slot[idx] = until;
    S->skip_wr = (uint8_t)((idx + 1u) % 16u);
}

static int skip_list_has(const char *call)
{
    if (!call || !call[0])
        return 0;
    for (unsigned i = 0u; i < 16u; ++i) {
        if (S->skip_calls[i][0] && fxp_rt_strcmp(S->skip_calls[i], call) == 0) {
            if (S->last_slot < S->skip_until_slot[i])
                return 1;
            S->skip_calls[i][0] = '\0';
            return 0;
        }
    }
    return 0;
}

static void full_auto_dispatch(void);

static int auto_qso_step_for_row(const struct ft8_rx_row *r, const struct fxp_radio_state *rs)
{
    char extra[16];
    extract_extra_token(r, extra, sizeof(extra));
    enum rx_extra_kind kind = classify_extra(r, extra);

    S->tx_report = (uint8_t)(r->snr_db + FT8_REPORT_BIAS);
    format_signed_rst(r->snr_db, S->pending_rst_sent, sizeof(S->pending_rst_sent));
    if (r->grid[0]) {
        fxp_rt_strlcpy(S->dx_grid, r->grid, sizeof(S->dx_grid));
        fxp_rt_strlcpy(S->pending_grid, r->grid, sizeof(S->pending_grid));
    }

    if (kind == RX_EXTRA_73) {
        log_pending_qso_now(rs->vfo_a_hz, rs->tx_power_deciwatts, r->grid);
        if (S->full_enabled)
            S->full_done++;
        S->auto_state = AUTO_OFF;
        S->auto_tries = 0u;
        S->auto_final_tx = 0u;
        S->auto_log_on_done = 0u;
        if (S->tx_phase == FT8_TX_ARMED)
            __atomic_store_n(&S->tx_phase, FT8_TX_IDLE, __ATOMIC_RELEASE);
        if (S->full_enabled)
            full_auto_dispatch();
        S->ui_dirty = 1u;
        return 1;
    }
    if (kind == RX_EXTRA_RR73 || kind == RX_EXTRA_RRR) {
        log_pending_qso_now(rs->vfo_a_hz, rs->tx_power_deciwatts, r->grid);
        S->auto_state = AUTO_ACTIVE;
        S->auto_tries = 0u;
        S->auto_final_tx = 1u;
        S->auto_log_on_done = 0u;
        arm_tx_internal(FT8_TX_5);
        return 1;
    }
    if (kind == RX_EXTRA_R_REPORT) {
        fxp_rt_strlcpy(S->pending_rst_rcvd, extra + 1, sizeof(S->pending_rst_rcvd));
        S->auto_state = AUTO_ACTIVE;
        S->auto_tries = 0u;
        S->auto_final_tx = S->cfg.end_with_rr73 ? 1u : 0u;
        S->auto_log_on_done = S->cfg.end_with_rr73 ? 1u : 0u;
        arm_tx_internal(FT8_TX_4);
        return 1;
    }
    if (kind == RX_EXTRA_REPORT) {
        fxp_rt_strlcpy(S->pending_rst_rcvd, extra, sizeof(S->pending_rst_rcvd));
        S->auto_state = AUTO_ACTIVE;
        S->auto_tries = 0u;
        S->auto_final_tx = 0u;
        S->auto_log_on_done = 0u;
        arm_tx_internal(FT8_TX_3);
        return 1;
    }
    /* Grid or plain call addressed to us -> send TX2 signal report. */
    S->auto_state = AUTO_ACTIVE;
    S->auto_tries = 0u;
    S->auto_final_tx = 0u;
    S->auto_log_on_done = 0u;
    arm_tx_internal(FT8_TX_2);
    return 1;
}

void ft8_app_on_row_select(const struct ft8_rx_row *row, int auto_trigger)
{
    if (!row) return;
    /* Keep user's TX audio offset fixed; only track RX frequency & opposite slot. */
    S->rx_offset_hz = row->frequency_hz;
    S->cfg.tx_slot = (uint8_t)(row->slot_parity ^ 1u);
    if (S->mode == MODE_JS8) {
        fxp_rt_strlcpy(S->js8_detail, row->text, sizeof(S->js8_detail));
        S->ui_dirty = 1u;
        return;
    }
    char sender[14];
    extract_token_at(row->text, row->sender, sender, sizeof(sender));

    if (sender[0] && fxp_rt_strcmp(sender, S->cfg.my_call) != 0) {
        if (fxp_rt_strcmp(S->dx_call, sender) != 0)
            S->dx_grid[0] = '\0';
        fxp_rt_strlcpy(S->dx_call, sender, sizeof(S->dx_call));
        if (row->grid[0])
            fxp_rt_strlcpy(S->dx_grid, row->grid, sizeof(S->dx_grid));
        else if (!S->dx_grid[0]) {
            char cached[5];
            if (ft8_call_grid_lookup(sender, cached))
                fxp_rt_strlcpy(S->dx_grid, cached, sizeof(S->dx_grid));
        }
    }

    S->tx_report = (uint8_t)(row->snr_db + FT8_REPORT_BIAS);

    if (auto_trigger) {
        fxp_rt_strlcpy(S->pending_call, S->dx_call, sizeof(S->pending_call));
        fxp_rt_strlcpy(S->pending_grid, S->dx_grid, sizeof(S->pending_grid));
        format_signed_rst(row->snr_db, S->pending_rst_sent, sizeof(S->pending_rst_sent));
        S->pending_rst_rcvd[0] = '\0';
        if (row_is_addressed_to_me(row)) {
            struct fxp_radio_state rs;
            K->radio.get_state(&rs);
            auto_qso_step_for_row(row, &rs);
        } else {
            ft8_app_arm_tx(FT8_TX_1);
        }
    } else {
        S->ui_dirty = 1u;
    }
}

static void append_col_row(uint8_t col, const struct ft8_rx_row *r)
{
    if (S->slot_total[col] < FT8_MAX_RESULTS) {
        S->slot_rows[col][S->slot_total[col]++] = *r;
    } else {
        fxp_rt_memmove(&S->slot_rows[col][0], &S->slot_rows[col][1],
                       (FT8_MAX_RESULTS - 1u) * sizeof(struct ft8_rx_row));
        S->slot_rows[col][FT8_MAX_RESULTS - 1u] = *r;
        if (S->slot_last_start[col] > 0u)
            S->slot_last_start[col]--;
        if (S->slot_scroll[col] > 0)
            S->slot_scroll[col]--;
        if (S->cfg.view_mode == 0u && S->focus_row >= 0 &&
            (uint8_t)(S->focus_row / FT8_MAX_RESULTS) == col) {
            int idx = S->focus_row % FT8_MAX_RESULTS;
            S->focus_row = (idx > 0) ? (int16_t)(col * FT8_MAX_RESULTS + idx - 1) : -1;
        }
    }
    int max_sc = (int)S->slot_total[col] - FT8_SPLIT_ROWS;
    if (max_sc < 0) max_sc = 0;
    if (S->slot_follow[col])
        S->slot_scroll[col] = (int16_t)max_sc;
    else if (S->slot_scroll[col] > max_sc)
        S->slot_scroll[col] = (int16_t)max_sc;
}

static void append_wide_row(const struct ft8_rx_row *r)
{
    if (S->wide_count < FT8_MAX_RESULTS * 2u) {
        S->wide_rows[S->wide_count++] = *r;
    } else {
        fxp_rt_memmove(&S->wide_rows[0], &S->wide_rows[1],
                       (FT8_MAX_RESULTS * 2u - 1u) * sizeof(struct ft8_rx_row));
        S->wide_rows[FT8_MAX_RESULTS * 2u - 1u] = *r;
        if (S->wide_scroll > 0)
            S->wide_scroll--;
        if (S->cfg.view_mode != 0u && S->focus_row >= 0)
            S->focus_row = (S->focus_row > 0) ? (int16_t)(S->focus_row - 1) : -1;
    }
    int max_sc = (int)S->wide_count - FT8_WIDE_ROWS;
    if (max_sc < 0) max_sc = 0;
    if (S->wide_follow)
        S->wide_scroll = (int16_t)max_sc;
    else if (S->wide_scroll > max_sc)
        S->wide_scroll = (int16_t)max_sc;
}

static void format_slot_sep(uint64_t slot, uint8_t col, struct ft8_rx_row *sep)
{
    fxp_rt_memset(sep, 0, sizeof(*sep));
    sep->is_sep = 1u;
    sep->slot_parity = col;
    struct fxp_time_sync ts;
    fxp_rt_memset(&ts, 0, sizeof(ts));
    ts.utc_us = slot * (uint64_t)ft8_modes[S->mode].period_ms * 1000ull
              + (uint64_t)((int64_t)S->cfg.utc_tz_min * 60000000ll);
    struct fxp_datetime dt;
    fxp_utc_us_to_datetime(&ts, &dt);
    fxp_rt_snprintf(sep->text, sizeof(sep->text), "%02u:%02u:%02u%s",
                    (unsigned)dt.hour, (unsigned)dt.min, (unsigned)dt.sec,
                    S->cfg.utc_tz_min == 0 ? "Z" : "");
}

static void stamp_col_slot_start(uint64_t slot)
{
    uint8_t col = (uint8_t)(slot & 1u);
    struct ft8_rx_row sep;
    format_slot_sep(slot, col, &sep);
    /* Reuse trailing separator if previous same-parity slot had 0 decodes. */
    if (S->slot_total[col] > 0u && S->slot_rows[col][S->slot_total[col] - 1u].is_sep)
        S->slot_rows[col][S->slot_total[col] - 1u] = sep;
    else
        append_col_row(col, &sep);
    S->slot_last_start[col] = S->slot_total[col];
    S->slot_last_count[col] = 0u;
    S->ui_dirty = 1u;
}

static void enrich_row_meta(struct ft8_rx_row *r, uint64_t freq_hz, uint32_t my_loc)
{
    if (!r || r->is_sep)
        return;
    r->has_my = S->cfg.my_call[0] && fxp_rt_strstr(r->text, S->cfg.my_call) != NULL;
    r->worked = 0u;
    r->is_new_grid_hot = 0u;
    r->cc[0] = '\0';
    if (S->mode == MODE_JS8)
        return;

    char call[14];
    size_t j = 0u;
    const char *cp = r->text + r->sender;
    while (*cp && *cp != ' ' && j + 1u < sizeof(call))
        call[j++] = *cp++;
    call[j] = '\0';

    if (call[0]) {
        r->worked = (uint8_t)ft8_log_is_worked(call, freq_hz);
        ft8_call_country(call, r->cc);
        if (r->grid[0]) {
            ft8_call_grid_remember(call, r->grid);
        } else {
            char cached[5];
            if (ft8_call_grid_lookup(call, cached))
                fxp_rt_memcpy(r->grid, cached, 5u);
        }
    }
    if (r->grid[0] && my_loc) {
        uint32_t rg = ft8_loc_parse(r->grid);
        if (rg)
            r->distance_km = ft8_loc_distance_km(my_loc, rg);
    }
    if (!r->worked && r->grid[0] && (r->is_cq || r->is_rr_or_73) && !ft8_log_is_grid_worked(r->grid))
        r->is_new_grid_hot = 1u;
}

static int peer_better(const struct ft8_full_peer *a, const struct ft8_full_peer *b)
{
    if (a->calling_me != b->calling_me)
        return a->calling_me > b->calling_me;
    if (S->cfg.sort_mode == FT8_SORT_DB) {
        if (a->db != b->db) return a->db > b->db;
        if (a->is_new_grid != b->is_new_grid) return a->is_new_grid > b->is_new_grid;
        return a->is_rr73 < b->is_rr73;
    }
    if (S->cfg.sort_mode == FT8_SORT_KM) {
        uint16_t ka = (a->km == FT8_DISTANCE_UNKNOWN) ? 0u : a->km;
        uint16_t kb = (b->km == FT8_DISTANCE_UNKNOWN) ? 0u : b->km;
        if (ka != kb) return ka > kb;
        if (a->is_new_grid != b->is_new_grid) return a->is_new_grid > b->is_new_grid;
        return a->db > b->db;
    }
    /* FT8_SORT_RARE: never-worked grid > CQ over RR73 > stronger SNR */
    if (a->is_new_grid != b->is_new_grid)
        return a->is_new_grid > b->is_new_grid;
    if (a->is_rr73 != b->is_rr73)
        return a->is_rr73 < b->is_rr73;
    return a->db > b->db;
}

static void full_queue_sort(void)
{
    for (uint8_t i = 1u; i < S->full_count; ++i) {
        struct ft8_full_peer key = S->full_queue[i];
        int j = (int)i - 1;
        while (j >= 0 && peer_better(&key, &S->full_queue[j])) {
            S->full_queue[j + 1] = S->full_queue[j];
            j--;
        }
        S->full_queue[j + 1] = key;
    }
}

static void full_queue_prune(uint64_t freq_hz)
{
    uint8_t wr = 0u;
    for (uint8_t i = 0u; i < S->full_count; ++i) {
        struct ft8_full_peer *p = &S->full_queue[i];
        if (ft8_log_is_worked(p->call, freq_hz))
            continue;
        if (!p->calling_me && skip_list_has(p->call))
            continue;
        if (!p->calling_me && p->is_rr73 && !S->cfg.full_chase_rr73)
            continue;
        p->is_new_grid = (p->grid[0] && !ft8_log_is_grid_worked(p->grid)) ? 1u : 0u;
        if (!p->calling_me && S->cfg.full_target_mode == 1u && !p->is_new_grid)
            continue;
        if (wr != i)
            S->full_queue[wr] = *p;
        wr++;
    }
    S->full_count = wr;
    full_queue_sort();
}

static void full_queue_consider_row(const struct ft8_rx_row *r, uint64_t freq_hz)
{
    if (!r || r->is_sep || S->mode == MODE_JS8 || r->worked)
        return;
    char call[14];
    extract_token_at(r->text, r->sender, call, sizeof(call));
    if (!call[0] || (S->cfg.my_call[0] && fxp_rt_strcmp(call, S->cfg.my_call) == 0))
        return;
    if (ft8_log_is_worked(call, freq_hz))
        return;

    int calling_me = row_is_addressed_to_me(r);
    if (!calling_me && skip_list_has(call))
        return;
    int is_rr = (r->is_rr_or_73 && S->cfg.full_chase_rr73) ? 1 : 0;
    if (!calling_me && !r->is_cq && !is_rr)
        return;

    int is_new_grid = (r->grid[0] && !ft8_log_is_grid_worked(r->grid)) ? 1 : 0;
    if (!calling_me && S->cfg.full_target_mode == 1u && !is_new_grid)
        return;

    /* Avoid re-queuing the station currently active in AUTO QSO. */
    if (S->auto_state == AUTO_ACTIVE && S->dx_call[0] && fxp_rt_strcmp(S->dx_call, call) == 0)
        return;

    struct ft8_full_peer cand;
    fxp_rt_memset(&cand, 0, sizeof(cand));
    fxp_rt_strlcpy(cand.call, call, sizeof(cand.call));
    fxp_rt_strlcpy(cand.grid, r->grid, sizeof(cand.grid));
    cand.hz = r->frequency_hz;
    cand.km = r->distance_km;
    cand.db = r->snr_db;
    cand.parity = r->slot_parity & 1u;
    cand.is_new_grid = (uint8_t)is_new_grid;
    cand.is_rr73 = (uint8_t)(!calling_me && !r->is_cq && is_rr);
    cand.calling_me = (uint8_t)calling_me;

    for (uint8_t i = 0u; i < S->full_count; ++i) {
        if (fxp_rt_strcmp(S->full_queue[i].call, call) == 0) {
            if (!cand.grid[0] && S->full_queue[i].grid[0])
                fxp_rt_strlcpy(cand.grid, S->full_queue[i].grid, sizeof(cand.grid));
            S->full_queue[i] = cand;
            full_queue_sort();
            return;
        }
    }
    if (S->full_count < FT8_FULL_PREVIEW) {
        S->full_queue[S->full_count++] = cand;
        full_queue_sort();
    } else if (peer_better(&cand, &S->full_queue[FT8_FULL_PREVIEW - 1u])) {
        S->full_queue[FT8_FULL_PREVIEW - 1u] = cand;
        full_queue_sort();
    }
}

void ft8_app_full_rebuild_queue(void)
{
    if (!K || !S)
        return;
    struct fxp_radio_state rs;
    K->radio.get_state(&rs);
    S->full_count = 0u;
    if (S->mode == MODE_JS8)
        return;
    for (int c = 0; c < 2; ++c) {
        for (uint8_t i = S->slot_last_start[c]; i < S->slot_total[c]; ++i)
            full_queue_consider_row(&S->slot_rows[c][i], rs.vfo_a_hz);
    }
    full_queue_prune(rs.vfo_a_hz);
    S->ui_dirty = 1u;
}

static void full_auto_dispatch(void)
{
    if (!K || !S || !S->full_enabled || S->mode == MODE_JS8)
        return;
    if (S->tx_phase == FT8_TX_SENDING || S->tx_phase == FT8_TX_DRAINING)
        return;
    struct fxp_radio_state rs;
    K->radio.get_state(&rs);
    full_queue_prune(rs.vfo_a_hz);

    if (S->full_count > 0u) {
        struct ft8_full_peer p = S->full_queue[0];
        if (S->full_count > 1u)
            fxp_rt_memmove(&S->full_queue[0], &S->full_queue[1],
                           (size_t)(S->full_count - 1u) * sizeof(struct ft8_full_peer));
        S->full_count--;

        /* Keep S->cfg.tx_offset_hz locked; only track DX RX freq & opposite TX slot. */
        fxp_rt_strlcpy(S->dx_call, p.call, sizeof(S->dx_call));
        fxp_rt_strlcpy(S->dx_grid, p.grid, sizeof(S->dx_grid));
        if (!S->dx_grid[0]) {
            char cached[5];
            if (ft8_call_grid_lookup(p.call, cached))
                fxp_rt_strlcpy(S->dx_grid, cached, sizeof(S->dx_grid));
        }
        S->rx_offset_hz = p.hz;
        S->cfg.tx_slot = (uint8_t)(p.parity ^ 1u);
        S->tx_report = (uint8_t)(p.db + FT8_REPORT_BIAS);

        fxp_rt_strlcpy(S->pending_call, S->dx_call, sizeof(S->pending_call));
        fxp_rt_strlcpy(S->pending_grid, S->dx_grid, sizeof(S->pending_grid));
        format_signed_rst(p.db, S->pending_rst_sent, sizeof(S->pending_rst_sent));
        S->pending_rst_rcvd[0] = '\0';

        S->auto_state = AUTO_ACTIVE;
        S->auto_tries = 0u;
        S->auto_final_tx = 0u;
        S->auto_log_on_done = 0u;
        S->full_cq_left = S->cfg.cq_rounds;
        arm_tx_internal(p.calling_me ? FT8_TX_2 : FT8_TX_1);
        S->ui_dirty = 1u;
        return;
    }

    if (S->cfg.full_auto_cq && (S->cfg.cq_rounds <= 0 || S->full_cq_left > 0)) {
        S->auto_state = AUTO_CQ;
        S->auto_tries = 0u;
        S->auto_final_tx = 0u;
        S->auto_log_on_done = 0u;
        arm_tx_internal(FT8_TX_CQ);
    } else {
        S->auto_state = AUTO_OFF;
        if (S->tx_phase == FT8_TX_ARMED)
            __atomic_store_n(&S->tx_phase, FT8_TX_IDLE, __ATOMIC_RELEASE);
    }
    S->ui_dirty = 1u;
}

void ft8_app_toggle_full_auto(void)
{
    if (!S || S->mode == MODE_JS8) {
        ft8_app_toast("FT8/FT4 ONLY", 1200u);
        return;
    }
    if (S->full_enabled) {
        ft8_app_halt_tx();
        ft8_app_toast("FULL AUTO STOPPED", 1200u);
    } else {
        S->full_enabled = 1u;
        S->full_cq_left = S->cfg.cq_rounds;
        ft8_app_full_rebuild_queue();
        if (S->auto_state != AUTO_ACTIVE && S->tx_phase != FT8_TX_SENDING && S->tx_phase != FT8_TX_DRAINING)
            full_auto_dispatch();
        ft8_app_toast("FULL AUTO STARTED", 1200u);
    }
    S->ui_dirty = 1u;
}

static void auto_qso_on_decode(const struct ft8_rx_row *r, const struct fxp_radio_state *rs)
{
    if (!r || r->is_sep || S->mode == MODE_JS8)
        return;
    if (!row_is_addressed_to_me(r))
        return;

    char call[14];
    extract_token_at(r->text, r->sender, call, sizeof(call));
    if (!call[0])
        return;

    /* 1. Active QSO reply from current DX station */
    if (S->auto_state == AUTO_ACTIVE && S->dx_call[0] && fxp_rt_strcmp(call, S->dx_call) == 0) {
        if (S->cfg.auto_qso || S->full_enabled) {
            S->rx_offset_hz = r->frequency_hz;
            S->cfg.tx_slot = (uint8_t)(r->slot_parity ^ 1u);
            auto_qso_step_for_row(r, rs);
            return;
        }
    }

    /* 2. Manual QSO logging fallback when AUTO QSO is disabled */
    if (!S->cfg.auto_qso && !S->full_enabled) {
        char extra[16];
        extract_extra_token(r, extra, sizeof(extra));
        enum rx_extra_kind k = classify_extra(r, extra);
        if (S->pending_call[0] && fxp_rt_strcmp(call, S->pending_call) == 0 &&
            (k == RX_EXTRA_RR73 || k == RX_EXTRA_RRR || k == RX_EXTRA_73)) {
            log_pending_qso_now(rs->vfo_a_hz, rs->tx_power_deciwatts, r->grid);
        }
        return;
    }

    /* 3. Unsolicited reply to our CQ or direct call while idle in FULL AUTO */
    if ((S->auto_state == AUTO_CQ || S->full_enabled) && S->auto_state != AUTO_ACTIVE) {
        if (S->full_enabled && r->worked)
            return;
        fxp_rt_strlcpy(S->dx_call, call, sizeof(S->dx_call));
        fxp_rt_strlcpy(S->dx_grid, r->grid, sizeof(S->dx_grid));
        if (!S->dx_grid[0]) {
            char cached[5];
            if (ft8_call_grid_lookup(call, cached))
                fxp_rt_strlcpy(S->dx_grid, cached, sizeof(S->dx_grid));
        }
        S->rx_offset_hz = r->frequency_hz;
        S->cfg.tx_slot = (uint8_t)(r->slot_parity ^ 1u);
        fxp_rt_strlcpy(S->pending_call, S->dx_call, sizeof(S->pending_call));
        fxp_rt_strlcpy(S->pending_grid, S->dx_grid, sizeof(S->pending_grid));
        S->pending_rst_rcvd[0] = '\0';
        auto_qso_step_for_row(r, rs);
    }
}

static void on_tx_completed(void)
{
    if (!K || !S || S->mode == MODE_JS8)
        return;
    struct fxp_radio_state rs;
    K->radio.get_state(&rs);

    if (S->auto_state == AUTO_ACTIVE) {
        if (S->auto_final_tx) {
            if (S->auto_log_on_done)
                log_pending_qso_now(rs.vfo_a_hz, rs.tx_power_deciwatts, "");
            if (S->full_enabled)
                S->full_done++;
            S->auto_state = AUTO_OFF;
            S->auto_tries = 0u;
            S->auto_final_tx = 0u;
            S->auto_log_on_done = 0u;
            if (S->full_enabled)
                full_auto_dispatch();
            return;
        }
        if (S->cfg.auto_qso || S->full_enabled) {
            S->auto_tries++;
            unsigned max_r = S->cfg.retries ? (unsigned)S->cfg.retries : 1u;
            if (S->auto_tries < max_r) {
                arm_tx_internal(S->tx_selection);
            } else {
                skip_list_add(S->dx_call);
                S->auto_state = AUTO_OFF;
                S->auto_tries = 0u;
                S->pending_call[0] = '\0';
                S->pending_grid[0] = '\0';
                ft8_app_toast("QSO TIMEOUT", 1200u);
                if (S->full_enabled)
                    full_auto_dispatch();
            }
        }
        return;
    }

    if (S->auto_state == AUTO_CQ && S->full_enabled) {
        full_queue_prune(rs.vfo_a_hz);
        if (S->full_count > 0u) {
            full_auto_dispatch();
            return;
        }
        if (S->cfg.full_auto_cq) {
            if (S->cfg.cq_rounds <= 0) {
                arm_tx_internal(FT8_TX_CQ);
            } else if (S->full_cq_left > 1) {
                S->full_cq_left--;
                arm_tx_internal(FT8_TX_CQ);
            } else {
                S->full_cq_left = 0;
                S->auto_state = AUTO_OFF;
            }
        } else {
            S->auto_state = AUTO_OFF;
        }
    }
}

void ft8_app_refresh_row_flags(void)
{
    if (!K || !S)
        return;
    struct fxp_radio_state rs;
    K->radio.get_state(&rs);
    uint32_t my_loc = ft8_loc_parse(S->cfg.my_grid);
    for (int c = 0; c < 2; ++c)
        for (uint8_t i = 0u; i < S->slot_total[c]; ++i)
            enrich_row_meta(&S->slot_rows[c][i], rs.vfo_a_hz, my_loc);
    for (uint8_t i = 0u; i < S->wide_count; ++i)
        enrich_row_meta(&S->wide_rows[i], rs.vfo_a_hz, my_loc);
    full_queue_prune(rs.vfo_a_hz);
    S->ui_dirty = 1u;
}

static void ingest_decoded_results(void)
{
    uint8_t parity = 0u;
    int first_batch = 0;
    size_t n = ft8_dsp_take_decoded(S->dsp, S->rx_tmp_rows, FT8_MAX_RESULTS, &parity, &first_batch);
    if (!n)
        return;

    struct fxp_radio_state rs;
    K->radio.get_state(&rs);
    uint32_t my_loc = ft8_loc_parse(S->cfg.my_grid);

    uint8_t col = parity & 1u;
    if (first_batch) {
        S->slot_dt_sum = 0;
        S->slot_dt_cnt = 0u;
        struct ft8_rx_row wsep;
        format_slot_sep(S->active_job_slot, col, &wsep);
        append_wide_row(&wsep);
    }
    for (size_t i = 0u; i < n; ++i) {
        struct ft8_rx_row r = S->rx_tmp_rows[i];
        r.is_sep = 0u;
        enrich_row_meta(&r, rs.vfo_a_hz, my_loc);

        append_col_row(col, &r);
        append_wide_row(&r);
        if (S->slot_last_count[col] < 255u)
            S->slot_last_count[col]++;
        S->slot_dt_sum += r.dt_ms;
        S->slot_dt_cnt++;

        auto_qso_on_decode(&r, &rs);
        full_queue_consider_row(&r, rs.vfo_a_hz);
    }
    if (S->slot_dt_cnt > 0u) {
        S->avg_dt_ms = (int16_t)(S->slot_dt_sum / (int32_t)S->slot_dt_cnt);
        S->has_avg_dt = 1u;
    }
    full_queue_prune(rs.vfo_a_hz);
    if (S->full_enabled && S->auto_state != AUTO_ACTIVE && S->full_count > 0u &&
        S->tx_phase != FT8_TX_SENDING && S->tx_phase != FT8_TX_DRAINING) {
        full_auto_dispatch();
    }
    S->ui_dirty = 1u;
}

static void trigger_decode_job(uint32_t budget_ms)
{
    /* The prior job may have published after the UI's previous poll. */
    ingest_decoded_results();
    struct ft8_deep_qso_ctx qso;
    fxp_rt_memset(&qso, 0, sizeof(qso));
    fxp_rt_strlcpy(qso.my_call, S->cfg.my_call, sizeof(qso.my_call));
    fxp_rt_strlcpy(qso.dx_call, S->dx_call, sizeof(qso.dx_call));
    qso.rx_hz = S->rx_offset_hz;
    qso.tx_hz = S->cfg.tx_offset_hz;
    qso.parity = S->slot_parity;
    if (S->tx_selection == FT8_TX_1 || S->tx_selection == FT8_TX_2)
        qso.qso_stage = 1u;
    else if (S->tx_selection == FT8_TX_3 || S->tx_selection == FT8_TX_4)
        qso.qso_stage = 2u;
    else if (S->tx_selection == FT8_TX_5)
        qso.qso_stage = 3u;
    if (ft8_dsp_prepare_decode(S->dsp, S->slot_parity, S->deep_decode && S->dec_task >= 0,
                               budget_ms, &qso) != 0)
        return;
    uint8_t col = S->slot_parity & 1u;
    S->slot_last_start[col] = S->slot_total[col];
    S->slot_last_count[col] = 0u;
    S->slot_dt_sum = 0;
    S->slot_dt_cnt = 0u;
    S->active_job_slot = S->last_slot;
    S->slot_sealed = 1u;
    S->ui_dirty = 1u;
    if (S->dec_task >= 0 && S->dec_flg > 0) {
        __atomic_store_n(&S->dec_pending, 1u, __ATOMIC_RELEASE);
        K->rtos.flg_set(S->dec_flg, FT8_DEC_FLG_WAKE);
    } else {
        ft8_dsp_run_decode(S->dsp, &S->stop_req);
        __atomic_fetch_add(&S->decode_runs, 1u, __ATOMIC_RELEASE);
        ingest_decoded_results();
        S->ui_dirty = 1u;
    }
}

static void pump_audio_rx_and_tx(struct ft8_app *app)
{
    const struct fxp_v2_ctx *k = app->k;
    for (;;) {
        size_t got = k->audio.rx_read(app->rx_audio_tmp, 1024u, NULL, NULL);
        if (got == 0u)
            break;
        uint8_t phase = __atomic_load_n(&app->tx_phase, __ATOMIC_ACQUIRE);
        if (phase == FT8_TX_SENDING || phase == FT8_TX_DRAINING)
            continue;
        if (__atomic_load_n(&app->align_active, __ATOMIC_ACQUIRE))
            ft8_align_feed_pcm(app->rx_audio_tmp, got);
        int new_blk = 0;
        ft8_dsp_push_pcm(app->dsp, app->rx_audio_tmp, got, &new_blk);
        if (new_blk)
            app->ui_dirty = 1u;
    }

    if (__atomic_load_n(&app->tx_phase, __ATOMIC_ACQUIRE) == FT8_TX_SENDING) {
        int tst = k->audio.tx_state();
        if (tst == FXP_TX_STATE_KEYED) {
            while (__atomic_load_n(&app->tx_phase, __ATOMIC_ACQUIRE) == FT8_TX_SENDING &&
                   k->audio.tx_space() >= 128u) {
                size_t cap = k->audio.tx_space();
                if (cap > 512u) cap = 512u;
                if (app->tx_pcm_sent == app->tx_pcm_size) {
                    size_t written = 0u;
                    while (written < cap && app->tx_lead_rem > 0u) {
                        app->tx_audio_tmp[written++] = 0;
                        app->tx_lead_rem--;
                    }
                    if (written < cap)
                        written += ft8_dsp_tx_next(app->dsp, app->tx_audio_tmp + written, cap - written);
                    app->tx_pcm_size = (uint16_t)written;
                    app->tx_pcm_sent = 0u;
                }
                size_t pending = (size_t)(app->tx_pcm_size - app->tx_pcm_sent);
                size_t write_count = pending < cap ? pending : cap;
                if (write_count == 0u)
                    break;
                const int16_t *pcm = app->tx_audio_tmp + app->tx_pcm_sent;
                size_t sent = k->audio.tx_write(pcm, write_count);
                app->tx_pcm_sent += (uint16_t)sent;
#ifdef FT8_SIM_TEST
                if (sent > 0u && g_sim_tx_count < FT8_SIM_TX_CAP) {
                    size_t room = FT8_SIM_TX_CAP - g_sim_tx_count;
                    size_t cpy = (sent < room) ? sent : room;
                    fxp_rt_memcpy(g_sim_tx_pcm + g_sim_tx_count, pcm, cpy * sizeof(int16_t));
                    g_sim_tx_count += cpy;
                }
#endif
                if (sent < write_count)
                    break;
            }
            uint8_t expected = FT8_TX_SENDING;
            if (app->tx_lead_rem == 0u && app->tx_pcm_size == app->tx_pcm_sent && ft8_dsp_tx_done(app->dsp) &&
                __atomic_compare_exchange_n(&app->tx_phase, &expected, FT8_TX_DRAINING,
                                            0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                k->audio.tx_end();
                app->ui_dirty = 1u;
            }
        } else if (tst == FXP_TX_STATE_FAULT ||
                   (tst == FXP_TX_STATE_IDLE && (uint32_t)(k->time.now_ms() - app->tx_start_ms) > 500u)) {
            uint8_t expected = FT8_TX_SENDING;
            __atomic_compare_exchange_n(&app->tx_phase, &expected, FT8_TX_DRAINING,
                                        0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
            app->ui_dirty = 1u;
        }
    }
}

static void ft8_audio_task(void *arg)
{
    struct ft8_app *app = (struct ft8_app *)arg;
    const struct fxp_v2_ctx *k = app->k;
    while (!__atomic_load_n(&app->stop_req, __ATOMIC_ACQUIRE)) {
        uint32_t ptn = 0u;
        uint32_t to = (__atomic_load_n(&app->tx_phase, __ATOMIC_ACQUIRE) == FT8_TX_SENDING) ? 10u : 20u;
        k->rtos.flg_wait(app->aud_flg, FT8_AUD_FLG_WAKE,
                         FXP_FLG_WAIT_OR | FXP_FLG_WAIT_CLR, &ptn, to);
        k->rtos.flg_clear(app->aud_flg, 0u);
        if (__atomic_load_n(&app->stop_req, __ATOMIC_ACQUIRE))
            break;
        pump_audio_rx_and_tx(app);
    }
}

static void ft8_decode_task(void *arg)
{
    struct ft8_app *app = (struct ft8_app *)arg;
    const struct fxp_v2_ctx *k = app->k;
    while (!__atomic_load_n(&app->stop_req, __ATOMIC_ACQUIRE)) {
        uint32_t ptn = 0u;
        k->rtos.flg_wait(app->dec_flg, FT8_DEC_FLG_WAKE,
                         FXP_FLG_WAIT_OR | FXP_FLG_WAIT_CLR, &ptn, 50u);
        k->rtos.flg_clear(app->dec_flg, 0u);
        if (__atomic_load_n(&app->stop_req, __ATOMIC_ACQUIRE))
            break;
        if (__atomic_exchange_n(&app->dec_pending, 0u, __ATOMIC_ACQ_REL)) {
            ft8_dsp_run_decode(app->dsp, &app->stop_req);
            __atomic_fetch_add(&app->decode_runs, 1u, __ATOMIC_RELEASE);
            app->ui_dirty = 1u;
        }
    }
}

static __attribute__((noinline)) int init_memory_pools(const struct fxp_v2_ctx *k, struct ft8_app **out_app)
{
    int fast_idx = -1;
    int bulk_idx = -1;
    for (size_t i = 0u; i < k->mem_count; ++i) {
        if ((k->mem[i].flags & FXP_MEM_FAST_SRAM) && fast_idx < 0)
            fast_idx = (int)i;
        else if ((k->mem[i].flags & FXP_MEM_MAIN_VRAM) && bulk_idx < 0)
            bulk_idx = (int)i;
    }
    if (bulk_idx < 0) {
        for (size_t i = 0u; i < k->mem_count; ++i) {
            if ((int)i != fast_idx) { bulk_idx = (int)i; break; }
        }
    }
    if (bulk_idx < 0 && fast_idx >= 0) {
        bulk_idx = fast_idx;
        fast_idx = -1;
    }
    if (bulk_idx < 0)
        return -1;

    /* Put temporary TLSF header at start of primary pool to avoid large stack frame */
    struct fxp_tlsf_pool bpool;
    if (fxp_tlsf_init(&bpool, k->mem[bulk_idx].base, k->mem[bulk_idx].bytes) != 0)
        return -1;
    for (size_t i = 0u; i < k->mem_count; ++i) {
        if ((int)i != bulk_idx && (int)i != fast_idx)
            fxp_tlsf_add_region(&bpool, k->mem[i].base, k->mem[i].bytes);
    }

    struct ft8_app *app = (struct ft8_app *)fxp_tlsf_alloc(&bpool, sizeof(*app), 16u);
    if (!app)
        return -1;

    fxp_rt_memset(app, 0, sizeof(*app));
    app->k = k;
    app->bulk_pool = bpool;
    if (fast_idx >= 0 && fxp_tlsf_init(&app->fast_pool, k->mem[fast_idx].base, k->mem[fast_idx].bytes) == 0)
        app->has_fast_pool = 1u;
    *out_app = app;
    return 0;
}

static int find_selectable_row(const struct ft8_rx_row *rows, int total, int from_idx, int dir)
{
    if (total <= 0)
        return -1;
    if (from_idx < 0) from_idx = 0;
    if (from_idx >= total) from_idx = total - 1;
    for (int i = from_idx; i >= 0 && i < total; i += dir)
        if (!rows[i].is_sep)
            return i;
    return -1;
}

static void ensure_scroll_visible(const struct ft8_rx_row *rows, int total, int vis_rows,
                                  int idx, int16_t *scroll_io, uint8_t *follow_io)
{
    int max_sc = (total > vis_rows) ? (total - vis_rows) : 0;
    int sc = (int)(*scroll_io);
    if (idx >= 0) {
        if (idx < sc) {
            sc = idx;
            /* Keep the slot-start timestamp divider directly above the row in view. */
            if (sc > 0 && rows[sc - 1].is_sep)
                sc--;
        } else if (idx >= sc + vis_rows) {
            sc = idx - vis_rows + 1;
        }
    }
    if (sc < 0) sc = 0;
    if (sc > max_sc) sc = max_sc;
    *scroll_io = (int16_t)sc;
    int last_sel = find_selectable_row(rows, total, total - 1, -1);
    *follow_io = (sc >= max_sc || (last_sel >= 0 && idx >= last_sel)) ? 1u : 0u;
}

static void scroll_sub_dial(int delta)
{
    if (delta == 0)
        return;
    int dir = (delta > 0) ? 1 : -1;
    int steps = (delta > 0) ? delta : -delta;

    const struct ft8_rx_row *rows;
    int total, vis_rows, cur = -1;
    int16_t *scroll_p;
    uint8_t *follow_p;
    int base = 0;

    if (S->cfg.view_mode == 0u) {
        uint8_t c = S->focus_col & 1u;
        rows = S->slot_rows[c];
        total = (int)S->slot_total[c];
        vis_rows = FT8_SPLIT_ROWS;
        scroll_p = &S->slot_scroll[c];
        follow_p = &S->slot_follow[c];
        base = (int)c * FT8_MAX_RESULTS;
        if (S->focus_row >= base && S->focus_row < base + total)
            cur = (int)S->focus_row - base;
    } else {
        rows = S->wide_rows;
        total = (int)S->wide_count;
        vis_rows = FT8_WIDE_ROWS;
        scroll_p = &S->wide_scroll;
        follow_p = &S->wide_follow;
        if (S->focus_row >= 0 && S->focus_row < total)
            cur = (int)S->focus_row;
    }

    if (total <= 0)
        return;

    int next = cur;
    int rem_steps = steps;
    if (next < 0) {
        int anchor = (int)(*scroll_p) + vis_rows - 1;
        if (anchor >= total) anchor = total - 1;
        next = find_selectable_row(rows, total, anchor, -1);
        if (next < 0)
            next = find_selectable_row(rows, total, 0, 1);
        rem_steps = steps - 1;
    }
    if (next >= 0) {
        for (int s = 0; s < rem_steps; ++s) {
            int cand = find_selectable_row(rows, total, next + dir, dir);
            if (cand < 0)
                break;
            next = cand;
        }
    }

    if (next >= 0) {
        S->focus_row = (int16_t)(base + next);
        ensure_scroll_visible(rows, total, vis_rows, next, scroll_p, follow_p);
        if (dir < 0 && find_selectable_row(rows, total, next - 1, -1) < 0 && next > 0 && rows[next - 1].is_sep)
            *scroll_p = (int16_t)(next - 1);
    } else {
        /* Column has only separators: still allow scrolling viewport if taller than window. */
        int max_sc = (total > vis_rows) ? (total - vis_rows) : 0;
        int sc = (int)(*scroll_p) + delta;
        if (sc < 0) sc = 0;
        if (sc > max_sc) sc = max_sc;
        *scroll_p = (int16_t)sc;
        *follow_p = (sc >= max_sc) ? 1u : 0u;
    }
    S->ui_dirty = 1u;
}

static void switch_focus_column(void)
{
    if (S->cfg.view_mode != 0u)
        return;
    S->focus_col ^= 1u;
    uint8_t c = S->focus_col & 1u;
    int total = (int)S->slot_total[c];
    int anchor = (int)S->slot_scroll[c] + FT8_SPLIT_ROWS - 1;
    if (anchor >= total) anchor = total - 1;
    int idx = find_selectable_row(S->slot_rows[c], total, anchor, -1);
    if (idx < 0)
        idx = find_selectable_row(S->slot_rows[c], total, 0, 1);
    if (idx >= 0) {
        S->focus_row = (int16_t)((int)c * FT8_MAX_RESULTS + idx);
        ensure_scroll_visible(S->slot_rows[c], total, FT8_SPLIT_ROWS, idx,
                              &S->slot_scroll[c], &S->slot_follow[c]);
    } else {
        S->focus_row = -1;
    }
    K->input.beep(1u);
    S->ui_dirty = 1u;
}

static void trigger_selected_qso(void)
{
    if (S->focus_row < 0)
        return;
    const struct ft8_rx_row *row = NULL;
    if (S->cfg.view_mode == 0u) {
        int c = S->focus_row / FT8_MAX_RESULTS;
        int idx = S->focus_row % FT8_MAX_RESULTS;
        if (c == (int)S->focus_col && idx >= 0 && idx < (int)S->slot_total[c] &&
            !S->slot_rows[c][idx].is_sep)
            row = &S->slot_rows[c][idx];
    } else if (S->focus_row < (int)S->wide_count && !S->wide_rows[S->focus_row].is_sep) {
        row = &S->wide_rows[S->focus_row];
    }
    if (row) {
        ft8_app_on_row_select(row, 1);
        K->input.beep(2u);
        S->ui_dirty = 1u;
    }
}

static void process_input_events(const struct fxp_v2_ctx *k)
{
    struct fxp_input_event ev;
    while (k->input.poll(&ev)) {
        if (ev.type == FXP_IN_KEY && ev.action == FXP_KEY_PRESS) {
            if (ev.code == FXP_KEY_BACK) {
                if (S->js8_detail[0]) {
                    S->js8_detail[0] = '\0';
                    S->ui_dirty = 1u;
                } else if (S->log_detail_open) {
                    S->log_detail_open = 0u;
                    S->ui_dirty = 1u;
                } else if (S->kb_target != KB_NONE) {
                    S->kb_target = KB_NONE;
                    S->ui_dirty = 1u;
                } else if (S->cur_page != PAGE_OPERATE) {
                    S->cur_page = PAGE_OPERATE;
                    S->ui_dirty = 1u;
                } else if (S->tx_phase != FT8_TX_IDLE) {
                    ft8_app_halt_tx();
                } else {
                    S->running = 0u;
                }
            } else if (ev.code == FXP_KEY_FAST) {
                S->fast_step ^= 1u;
                S->ui_dirty = 1u;
            } else if (ev.code == FXP_KEY_SUB_DIAL && S->kb_target == KB_NONE && !S->js8_detail[0]) {
                if (S->cur_page == PAGE_OPERATE) {
                    switch_focus_column();
                } else if (S->cur_page == PAGE_SETUP && !S->log_detail_open) {
                    ft8_log_cycle_band_filter();
                    K->input.beep(1u);
                }
            } else if (ev.code == FXP_KEY_FUNC && S->kb_target == KB_NONE && !S->js8_detail[0]) {
                if (S->cur_page == PAGE_OPERATE) {
                    trigger_selected_qso();
                } else if (S->cur_page == PAGE_SETUP) {
                    if (S->log_detail_open)
                        S->log_detail_open = 0u;
                    else if (ft8_log_filtered_count(S->log_band_filter) > 0u)
                        S->log_detail_open = 1u;
                    K->input.beep(1u);
                    S->ui_dirty = 1u;
                }
            }
        } else if (ev.type == FXP_IN_DIAL) {
            if (ev.code == FXP_DIAL_SUB && S->cur_page == PAGE_OPERATE &&
                S->kb_target == KB_NONE && !S->js8_detail[0]) {
                scroll_sub_dial((int)ev.delta);
            } else if (ev.code == FXP_DIAL_SUB && S->cur_page == PAGE_SETUP &&
                       S->kb_target == KB_NONE && !S->js8_detail[0]) {
                ft8_log_scroll_sel((int)ev.delta);
            } else if (ev.code == FXP_DIAL_MAIN || ev.code == FXP_DIAL_SUB) {
                int32_t hz = (int32_t)S->rx_offset_hz + (int32_t)ev.delta * (S->fast_step ? 50 : 10);
                if (hz < 200) hz = 200;
                if (hz > 2800) hz = 2800;
                S->rx_offset_hz = (uint16_t)hz;
                if (!S->cfg.tx_hold)
                    S->cfg.tx_offset_hz = (uint16_t)hz;
                S->ui_dirty = 1u;
            }
        } else if (ev.type == FXP_IN_TOUCH) {
            ft8_ui_handle_touch(ev.action, (int)ev.x, (int)ev.y);
        }
    }
}

static void service_slot_and_align(const struct fxp_v2_ctx *k, uint32_t now_ms)
{
    const struct ft8_mode_spec *mode = &ft8_modes[S->mode];
    if (S->align_state == ALIGN_WAIT) {
        if (__atomic_load_n(&S->align_edge_ready, __ATOMIC_ACQUIRE)) {
            __atomic_store_n(&S->align_edge_ready, 0u, __ATOMIC_RELEASE);
            uint64_t boundary_utc_ms = S->align_edge_boundary_utc_us / 1000ull;
            int32_t phase_ms = (int32_t)(boundary_utc_ms % mode->period_ms);
            if (phase_ms > (mode->period_ms / 2))
                phase_ms -= mode->period_ms;
            int32_t adj_ms = -phase_ms;
            k->time.adjust_utc_ms(adj_ms);
            int32_t new_off = (int32_t)S->cfg.time_offset_ms + adj_ms;
            while (new_off > 7500) new_off -= FT8_PERIOD_MS;
            while (new_off < -7500) new_off += FT8_PERIOD_MS;
            S->cfg.time_offset_ms = (int16_t)new_off;
            S->cfg.offset_configured = 1u;
            S->align_state = ALIGN_SET;
            ft8_resync_slot_after_clock_change();
            ft8_app_toast("AUTO ALIGN LOCKED", 1400u);
            S->ui_dirty = 1u;
        } else {
            uint32_t elapsed = (uint32_t)(now_ms - S->align_start_ms);
            if (elapsed >= FT8_ALIGN_TIMEOUT_MS) {
                __atomic_store_n(&S->align_active, 0u, __ATOMIC_RELEASE);
                S->align_state = ALIGN_MISS;
                ft8_app_toast("AUTO ALIGN: NO SIGNAL", 1500u);
                S->ui_dirty = 1u;
            } else {
                int32_t rem_s = (int32_t)((FT8_ALIGN_TIMEOUT_MS - elapsed + 999u) / 1000u);
                if (rem_s != S->align_last_rem_s) {
                    S->align_last_rem_s = rem_s;
                    S->ui_dirty = 1u;
                }
            }
        }
    }

    struct fxp_time_sync ts = {0};
    if (k->time.get_utc_sync(&ts) != 0)
        return;
    uint64_t utc_ms = ts.utc_us / 1000u;
    int sec = (int)(utc_ms / 1000u % 60u);
    uint64_t slot = utc_ms / mode->period_ms;
    uint8_t parity = (uint8_t)(slot & 1u);
    uint16_t elapsed_ms = (uint16_t)(utc_ms % mode->period_ms);
    S->slot_elapsed_ms = elapsed_ms;

    if (sec != S->rtc_prev_sec) {
        S->rtc_prev_sec = sec;
        S->ui_dirty = 1u;
    }

    ingest_decoded_results();

    if (slot != S->last_slot) {
        if (slot == S->last_slot + 1u && !S->slot_sealed && !ft8_dsp_worker_busy(S->dsp)) {
            uint32_t budget_ms = (S->mode == MODE_FT8) ? 12000u : 2500u;
            trigger_decode_job(budget_ms);
        }
        S->last_slot = slot;
        S->slot_parity = parity;
        S->slot_sealed = 0u;
        stamp_col_slot_start(slot);
        ft8_dsp_begin_slot(S->dsp, ft8_loc_parse(S->cfg.my_grid), S->mode);
        if (S->mode == MODE_FT8 && S->tx_phase == FT8_TX_ARMED && S->cfg.tx_slot == parity &&
            elapsed_ms < 2000u && S->align_state != ALIGN_WAIT)
            start_tx_transmission();
    }
    if (S->mode != MODE_FT8 && S->tx_phase == FT8_TX_ARMED && S->align_state != ALIGN_WAIT) {
        int continuation = S->mode == MODE_JS8 && S->js8_tx_frame > 0u;
        if (continuation && (slot > S->js8_next_slot ||
            (slot == S->js8_next_slot && elapsed_ms >= mode->signal_ms + 80u))) {
            finish_tx_stop();
            ft8_app_toast("JS8 TX SLOT MISSED", 1500u);
        } else if ((continuation ? slot == S->js8_next_slot : S->cfg.tx_slot == parity) &&
                   elapsed_ms >= mode->signal_ms - 40u && elapsed_ms < mode->signal_ms + 80u) {
            start_tx_transmission();
        }
    }

    if (ft8_dsp_slot_ready(S->dsp) && !S->slot_sealed && !ft8_dsp_worker_busy(S->dsp)) {
        uint32_t rem_in_t = (elapsed_ms < mode->period_ms) ? (mode->period_ms - elapsed_ms) : 0u;
        uint32_t budget_ms = (S->mode == MODE_FT8) ? (rem_in_t + 12000u) : (rem_in_t + 2500u);
        trigger_decode_job(budget_ms);
    }

    uint8_t phase = __atomic_load_n(&S->tx_phase, __ATOMIC_ACQUIRE);
    uint32_t tx_timeout_ms = mode->symbols * mode->symbol_samples / 8u + 2000u;
    if ((phase == FT8_TX_SENDING || phase == FT8_TX_DRAINING) &&
        (int32_t)(now_ms - S->tx_start_ms) >= (int32_t)tx_timeout_ms) {
        ft8_app_halt_tx();
        ft8_app_toast("TX TIMEOUT", 1500u);
    } else if (phase == FT8_TX_DRAINING) {
        int tst = k->audio.tx_state();
        if (tst == FXP_TX_STATE_IDLE || tst == FXP_TX_STATE_FAULT) {
            int ok = (tst == FXP_TX_STATE_IDLE);
            int next_js8 = S->mode == MODE_JS8 && ok &&
                           S->tx_pcm_size == S->tx_pcm_sent && ft8_dsp_tx_done(S->dsp) &&
                           S->js8_tx_frame + 1u < S->js8_tx_frames;
            finish_tx_stop();
            if (next_js8) {
                ++S->js8_tx_frame;
                __atomic_store_n(&S->tx_phase, FT8_TX_ARMED, __ATOMIC_RELEASE);
            } else if (ok && S->mode != MODE_JS8) {
                on_tx_completed();
            }
        }
    }
}

static int ft8_main(const struct fxp_v2_ctx *k)
{
    if (!k || k->abi_version != FXP_ABI_VERSION || k->mem_count == 0u || !k->mem)
        return -1;
    K = k;
    if (init_memory_pools(k, &S) != 0) {
        K = NULL;
        return -1;
    }

    S->aud_flg   = k->rtos.flg_create();
    S->dec_flg   = k->rtos.flg_create();
    S->state_sem = k->rtos.sem_create(1, 1);

    /* Allocate large bulk objects (waterfall vis + decode 32K stack) cleanly */
    S->wf_vis = (uint8_t *)ft8_mem_alloc_bulk(FT8_WF_VIS_ROWS * FT8_WF_VIS_BINS, 16u);
    void *dec_stack = ft8_mem_alloc_bulk(FT8_DECODE_STACK_BYTES, 16u);
    void *aud_stack = ft8_mem_alloc_fast(FT8_AUDIO_STACK_BYTES, 16u);
    if (!S->wf_vis || !dec_stack || !aud_stack) {
        S = NULL; K = NULL;
        return -1;
    }
    fxp_rt_memset(S->wf_vis, 0, FT8_WF_VIS_ROWS * FT8_WF_VIS_BINS);
    ft8_ui_init_lut(S->wf_lut);

    S->dsp = ft8_dsp_init(k, S->spec_live, S->spec_peak, S->wf_vis, &S->wf_vis_head, S->state_sem);
    if (!S->dsp) {
        S = NULL; K = NULL;
        return -1;
    }

    init_default_cfg(&S->cfg);
    if (ft8_cfg_load(&S->cfg) != 0 || S->cfg.magic != FT8_APP_MAGIC)
        init_default_cfg(&S->cfg);
    S->deep_decode = S->cfg.deep_decode;

    struct fxp_radio_state rs;
    k->radio.get_state(&rs);
    if (rs.my_call[0] && fxp_rt_strcmp(S->cfg.my_call, "N0CALL") == 0)
        fxp_rt_strlcpy(S->cfg.my_call, rs.my_call, sizeof(S->cfg.my_call));

    struct fxp_time_sync ts;
    fxp_rt_memset(&ts, 0, sizeof(ts));
    k->time.get_utc_sync(&ts);
    if (ts.source == 0u && !ts.locked && S->cfg.offset_configured && S->cfg.time_offset_ms != 0)
        k->time.adjust_utc_ms((int32_t)S->cfg.time_offset_ms);

    S->cur_page = PAGE_OPERATE;
    S->rx_offset_hz = S->cfg.tx_offset_hz;
    S->slot_follow[0] = S->slot_follow[1] = 1u;
    S->wide_follow = 1u;
    S->focus_col = 0u;
    S->focus_row = -1;
    S->touch_seen_down = 0u;
    S->align_last_rem_s = -1;
    S->running = 1u;
    S->ui_dirty = 1u;
    ft8_log_refresh_recent();
    ft8_resync_slot_after_clock_change();

    k->input.set_key_passthrough(FXP_KEY_SDX, 1);
    k->input.set_key_passthrough(FXP_KEY_PWR_LOCK, 1);
    k->audio.set_sample_rate(FT8_SAMPLE_RATE);
    fxp_cat_set_mode(k, 0u, FXP_MODE_DATA_U);
    fxp_cat_set_filter_hz(k, 3000u);
#ifdef FT8_SIM_TEST
    g_sim_sample_rate = FT8_SAMPLE_RATE;
    g_sim_filter_hz = 3000u;
#endif

    S->aud_task = k->rtos.task_create(ft8_audio_task, S, aud_stack, FT8_AUDIO_STACK_BYTES, FXP_PRIO_AUDIO, "ft8-aud");
    S->dec_task = k->rtos.task_create(ft8_decode_task, S, dec_stack, FT8_DECODE_STACK_BYTES, FXP_PRIO_BG, "ft8-dec");
    k->audio.rx_enable(1, S->aud_flg, FT8_AUD_FLG_WAKE);

    ft8_ui_draw_frame(S);
    S->last_draw_ms = k->time.now_ms();
    S->ui_dirty = 0u;

    while (S->running && !k->exit_requested()) {
        k->pump();
        if (S->aud_task < 0)
            pump_audio_rx_and_tx(S);

        process_input_events(k);

        uint32_t now_ms = k->time.now_ms();
        service_slot_and_align(k, now_ms);

        if (S->running && (S->ui_dirty || (uint32_t)(now_ms - S->last_draw_ms) >= 100u)) {
            S->ui_dirty = 0u;
            ft8_ui_draw_frame(S);
            S->last_draw_ms = now_ms;
        }
        if (S->running)
            k->rtos.delay_ms(16u);
    }

    /* Clean self-teardown */
    k->audio.rx_enable(0, 0, 0u);
    if (__atomic_load_n(&S->tx_phase, __ATOMIC_ACQUIRE) != FT8_TX_IDLE) {
        k->audio.tx_abort();
        if (S->tx_split_active) {
            fxp_cat_set_split_hz(k, 0, S->tx_split_rx_hz);
            S->tx_split_active = 0u;
        }
    }
    __atomic_store_n(&S->stop_req, 1, __ATOMIC_RELEASE);
    if (S->aud_flg > 0) k->rtos.flg_set(S->aud_flg, FT8_AUD_FLG_WAKE);
    if (S->dec_flg > 0) k->rtos.flg_set(S->dec_flg, FT8_DEC_FLG_WAKE);
    if (S->aud_task >= 0) k->rtos.task_join(S->aud_task, 1000u);
    if (S->dec_task >= 0) k->rtos.task_join(S->dec_task, 2000u);
    if (S->aud_flg > 0)   k->rtos.flg_delete(S->aud_flg);
    if (S->dec_flg > 0)   k->rtos.flg_delete(S->dec_flg);
    if (S->state_sem > 0) k->rtos.sem_delete(S->state_sem);

    ft8_cfg_save(&S->cfg);
    S = NULL;
    K = NULL;
    return 0;
}

FXP_DECLARE_PLUGIN(ft8_main);

#ifdef FT8_SIM_TEST
unsigned ft8_sim_decode_count(int col)
{
    if (!S || col < 0 || col > 1) return 0u;
    unsigned cnt = 0u;
    for (unsigned i = S->slot_last_start[col]; i < S->slot_total[col]; ++i)
        if (!S->slot_rows[col][i].is_sep)
            ++cnt;
    return cnt;
}

int ft8_sim_decode_row(int col, unsigned idx, char *out_text, size_t cap, int *out_snr, unsigned *out_hz)
{
    if (!S || col < 0 || col > 1) return -1;
    unsigned seen = 0u;
    for (unsigned i = S->slot_last_start[col]; i < S->slot_total[col]; ++i) {
        const struct ft8_rx_row *r = &S->slot_rows[col][i];
        if (r->is_sep)
            continue;
        if (seen++ == idx) {
            if (out_text && cap) fxp_rt_strlcpy(out_text, r->text, cap);
            if (out_snr) *out_snr = r->snr_db;
            if (out_hz) *out_hz = r->frequency_hz;
            return 0;
        }
    }
    return -1;
}

int ft8_sim_decode_meta(int col, unsigned idx, char *out_cc, char *out_grid,
                        int *out_km, int *out_worked, int *out_hot)
{
    if (!S || col < 0 || col > 1) return -1;
    unsigned seen = 0u;
    for (unsigned i = S->slot_last_start[col]; i < S->slot_total[col]; ++i) {
        const struct ft8_rx_row *r = &S->slot_rows[col][i];
        if (r->is_sep)
            continue;
        if (seen++ == idx) {
            if (out_cc) fxp_rt_strlcpy(out_cc, r->cc, 4u);
            if (out_grid) fxp_rt_strlcpy(out_grid, r->grid, 6u);
            if (out_km) *out_km = (r->distance_km == FT8_DISTANCE_UNKNOWN) ? -1 : (int)r->distance_km;
            if (out_worked) *out_worked = (int)r->worked;
            if (out_hot) *out_hot = (int)r->is_new_grid_hot;
            return 0;
        }
    }
    return -1;
}

void ft8_sim_call_country(const char *call, char *out_cc)
{
    if (out_cc) ft8_call_country(call, out_cc);
}

int ft8_sim_grid_worked(const char *grid4)
{
    return ft8_log_is_grid_worked(grid4);
}

void ft8_sim_log_state(int *out_count, int *out_sel, int *out_detail, int *out_band)
{
    if (!S) return;
    if (out_count)  *out_count  = (int)ft8_log_filtered_count(S->log_band_filter);
    if (out_sel)    *out_sel    = (int)S->log_sel;
    if (out_detail) *out_detail = (int)S->log_detail_open;
    if (out_band)   *out_band   = (int)S->log_band_filter;
}

int ft8_sim_auto_state(void)     { return S ? (int)S->auto_state : -1; }
int ft8_sim_full_enabled(void)   { return S ? (int)S->full_enabled : 0; }
int ft8_sim_full_count(void)     { return S ? (int)S->full_count : 0; }
int ft8_sim_full_done(void)      { return S ? (int)S->full_done : 0; }
int ft8_sim_tx_selection(void)   { return S ? (int)S->tx_selection : -1; }
const char *ft8_sim_tx_text(void){ return S ? S->tx_text : ""; }
void ft8_sim_cfg_auto(int *target, int *rr73, int *auto_cq, int *cq_rounds)
{
    if (!S) return;
    if (target)    *target = (int)S->cfg.full_target_mode;
    if (rr73)      *rr73 = (int)S->cfg.full_chase_rr73;
    if (auto_cq)   *auto_cq = (int)S->cfg.full_auto_cq;
    if (cq_rounds) *cq_rounds = (int)S->cfg.cq_rounds;
}

void ft8_sim_inject_rx(const char *text, int snr_db, unsigned hz, int parity)
{
    if (!K || !S || !text || !text[0])
        return;
    struct ft8_rx_row r;
    fxp_rt_memset(&r, 0, sizeof(r));
    fxp_rt_strlcpy(r.text, text, sizeof(r.text));
    r.snr_db = (int8_t)snr_db;
    r.frequency_hz = (uint16_t)hz;
    r.slot_parity = (uint8_t)(parity & 1);
    r.distance_km = FT8_DISTANCE_UNKNOWN;

    /* Tokenize up to 4 words to locate sender, grid, CQ, and RR/RRR/RR73. */
    size_t offs[4] = { 0u, 0u, 0u, 0u };
    char tok[4][14];
    fxp_rt_memset(tok, 0, sizeof(tok));
    int nt = 0;
    const char *p = r.text;
    while (*p && nt < 4) {
        while (*p == ' ') p++;
        if (!*p) break;
        offs[nt] = (size_t)(p - r.text);
        size_t j = 0u;
        while (*p && *p != ' ' && j + 1u < sizeof(tok[0]))
            tok[nt][j++] = *p++;
        tok[nt][j] = '\0';
        nt++;
    }
    if (nt >= 2 && fxp_rt_strcmp(tok[0], "CQ") == 0) {
        r.is_cq = 1u;
        int snd_i = (nt >= 4 || (nt == 3 && fxp_rt_strlen(tok[1]) <= 4u && !ft8_loc_parse(tok[2]) &&
                     !(tok[1][0] >= '0' && tok[1][0] <= '9'))) ? 2 : 1;
        if (nt == 4) snd_i = 2;
        else if (nt == 3 && (fxp_rt_strcmp(tok[1], "DX") == 0 || fxp_rt_strcmp(tok[1], "POTA") == 0)) snd_i = 2;
        else snd_i = 1;
        r.sender = (uint8_t)offs[snd_i];
        if (snd_i + 1 < nt) {
            const char *ex = tok[snd_i + 1];
            if (fxp_rt_strcmp(ex, "RR73") != 0 && ft8_loc_parse(ex))
                fxp_rt_strlcpy(r.grid, ex, sizeof(r.grid));
        }
    } else if (nt >= 2) {
        r.recipient = (uint8_t)offs[0];
        r.sender = (uint8_t)offs[1];
        if (nt >= 3) {
            const char *ex = tok[2];
            if (fxp_rt_strcmp(ex, "RR") == 0 || fxp_rt_strcmp(ex, "RRR") == 0 || fxp_rt_strcmp(ex, "RR73") == 0)
                r.is_rr_or_73 = 1u;
            else if (ft8_loc_parse(ex))
                fxp_rt_strlcpy(r.grid, ex, sizeof(r.grid));
        }
    }

    struct fxp_radio_state rs;
    K->radio.get_state(&rs);
    uint32_t my_loc = ft8_loc_parse(S->cfg.my_grid);
    enrich_row_meta(&r, rs.vfo_a_hz, my_loc);
    uint8_t col = r.slot_parity & 1u;
    append_col_row(col, &r);
    append_wide_row(&r);
    auto_qso_on_decode(&r, &rs);
    full_queue_consider_row(&r, rs.vfo_a_hz);
    full_queue_prune(rs.vfo_a_hz);
    if (S->full_enabled && S->auto_state != AUTO_ACTIVE && S->full_count > 0u &&
        S->tx_phase != FT8_TX_SENDING && S->tx_phase != FT8_TX_DRAINING) {
        full_auto_dispatch();
    }
    S->ui_dirty = 1u;
}

unsigned ft8_sim_col_total(int col)
{
    if (!S || col < 0 || col > 1) return 0u;
    return S->slot_total[col];
}

int ft8_sim_col_row(int col, unsigned idx, char *out_text, size_t cap, int *out_is_sep)
{
    if (!S || col < 0 || col > 1 || idx >= S->slot_total[col]) return -1;
    const struct ft8_rx_row *r = &S->slot_rows[col][idx];
    if (out_text && cap) fxp_rt_strlcpy(out_text, r->text, cap);
    if (out_is_sep) *out_is_sep = (int)r->is_sep;
    return 0;
}

unsigned ft8_sim_rx_hz(void)         { return S ? (unsigned)S->rx_offset_hz : 0u; }
unsigned ft8_sim_tx_hz(void)         { return S ? (unsigned)S->cfg.tx_offset_hz : 0u; }
int      ft8_sim_cur_page(void)      { return S ? (int)S->cur_page : 0; }
int      ft8_sim_focus_col(void)     { return S ? (int)S->focus_col : -1; }
int      ft8_sim_focus_row(void)     { return S ? (int)S->focus_row : -1; }
int      ft8_sim_col_scroll(int col) { return (S && col >= 0 && col <= 1) ? (int)S->slot_scroll[col] : 0; }
const char *ft8_sim_dx_call(void)    { return S ? S->dx_call : ""; }
int      ft8_sim_deep_enabled(void)  { return S && S->deep_decode; }
int      ft8_sim_mode(void)          { return S ? (int)S->mode : -1; }
int      ft8_sim_tx_phase(void)      { return S ? (int)S->tx_phase : -1; }
int      ft8_sim_align_state(void)   { return S ? (int)(S->align_state == ALIGN_WAIT ? 1 : 0) : 0; }
uint64_t ft8_sim_utc_ms(void)
{
    if (!K) return 0ull;
    struct fxp_time_sync ts;
    fxp_rt_memset(&ts, 0, sizeof(ts));
    K->time.get_utc_sync(&ts);
    return ts.utc_us / 1000ull;
}
int      ft8_sim_time_offset_ms(void){ return S ? (int)S->cfg.time_offset_ms : 0; }
int      ft8_sim_split_seen(void)    { return S ? (int)S->tx_split_seen_ever : 0; }
int      ft8_sim_split_active(void)  { return S ? (int)S->tx_split_active : 0; }
unsigned ft8_sim_filter_hz(void)     { return (unsigned)g_sim_filter_hz; }
unsigned ft8_sim_sample_rate(void)   { return (unsigned)g_sim_sample_rate; }
size_t   ft8_sim_tx_capture_count(void) { return g_sim_tx_count; }
const int16_t *ft8_sim_tx_capture_ptr(void) { return g_sim_tx_pcm; }
const char *ft8_sim_my_call(void)    { return S ? S->cfg.my_call : ""; }
uint32_t ft8_sim_decode_runs(void)   { return S ? __atomic_load_n(&S->decode_runs, __ATOMIC_ACQUIRE) : 0u; }
int      ft8_sim_worker_busy(void)   { return ft8_dsp_worker_busy(S ? S->dsp : NULL); }
#ifdef FT8_SIM_TEST
int      ft8_sim_deep_dump(float f0, float *dst, int cap) { return ft8_dsp_deep_dump(S->dsp, f0, dst, cap); }
void     ft8_sim_deep_spec(int blk, int first_bin, int count, float *dst) { ft8_dsp_deep_spec(S->dsp, blk, first_bin, count, dst); }
void     ft8_sim_deep_fftcheck(float *out) { ft8_dsp_deep_fftcheck(S->dsp, out); }
void     ft8_sim_deep_stats(int *out) { ft8_dsp_deep_stats(S->dsp, out); }
int      ft8_sim_deep_probe3(float f0, float xdt, float base, float step, int n, float *out, int *info) { return ft8_dsp_deep_probe3(S->dsp, f0, xdt, base, step, n, out, info); }
void     ft8_sim_restore_pcm(const int16_t *src, int n) { ft8_dsp_restore_pcm(S->dsp, src, n); }
#endif
void     ft8_sim_set_deep(int on)    { if (S) { S->deep_decode = on ? 1u : 0u; S->cfg.deep_decode = S->deep_decode; } }
int      ft8_sim_deep_pass(void)     { return S ? (int)ft8_dsp_deep_pass(S->dsp) : 0; }
void     ft8_sim_set_qso(const char *my_call, const char *dx_call, unsigned rx_hz, unsigned stage)
{
    if (!S) return;
    if (my_call) fxp_rt_strlcpy(S->cfg.my_call, my_call, sizeof(S->cfg.my_call));
    if (dx_call) fxp_rt_strlcpy(S->dx_call, dx_call, sizeof(S->dx_call));
    if (rx_hz >= 200u && rx_hz <= 2900u) S->rx_offset_hz = (uint16_t)rx_hz;
    if (stage < FT8_TX_MESSAGES) S->tx_selection = (uint8_t)stage;
}
void     ft8_sim_pool_avail(size_t *bulk, size_t *fast)
{
    if (bulk) *bulk = S ? fxp_tlsf_avail(&S->bulk_pool) : 0u;
    if (fast) *fast = (S && S->has_fast_pool) ? fxp_tlsf_avail(&S->fast_pool) : 0u;
}
int      ft8_sim_worked_check(const char *call, uint64_t freq_hz) { return ft8_log_is_worked(call, freq_hz); }

/* Host-only wall clock and trace buffer for the deep-decoder benchmark. */
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>

static char   g_sim_trace[1u << 16];
static unsigned g_sim_trace_len;
static int    g_sim_trace_on;
static LARGE_INTEGER g_sim_qpf;

double ft8_sim_wall_ms(void)
{
    LARGE_INTEGER c;
    if (!g_sim_qpf.QuadPart)
        QueryPerformanceFrequency(&g_sim_qpf);
    QueryPerformanceCounter(&c);
    return 1000.0 * (double)c.QuadPart / (double)g_sim_qpf.QuadPart;
}

void ft8_sim_trace(const char *fmt, ...)
{
    if (!g_sim_trace_on)
        return;
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    if ((unsigned)n >= sizeof(line))
        n = (int)sizeof(line) - 1;
    if (g_sim_trace_len + (unsigned)n + 1u >= sizeof(g_sim_trace))
        return;
    fxp_rt_memcpy(g_sim_trace + g_sim_trace_len, line, (size_t)n);
    g_sim_trace_len += (unsigned)n;
    g_sim_trace[g_sim_trace_len++] = '\n';
}

int ft8_sim_trace_take(char *out, int cap)
{
    int n = (int)g_sim_trace_len;
    if (cap <= 0)
        return 0;
    if (n + 1 > cap)
        n = cap - 1;
    if (n > 0)
        fxp_rt_memcpy(out, g_sim_trace, (size_t)n);
    out[n] = '\0';
    g_sim_trace_len = 0u;
    return n;
}

void ft8_sim_trace_set(int on, int clear)
{
    g_sim_trace_on = on;
    if (clear)
        g_sim_trace_len = 0u;
}
#endif
