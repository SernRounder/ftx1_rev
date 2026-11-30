#include "ft8_app.h"
#include "js8_codec.h"

const struct fxp_v2_ctx *K = NULL;
struct ft8_app *S = NULL;

const struct ft8_mode_spec ft8_modes[MODE_COUNT] = {
    [MODE_FT8] = { "FT8", FT8_PERIOD_MS, 13450, 500, FT8_SYMBOL_SAMPLES, FT8_TX_SYMBOLS },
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
    S->slot_page[0] = S->slot_page[1] = 0u;
    S->wide_count = S->wide_page = S->has_avg_dt = 0u;
    S->focus_row = -1;
    S->js8_detail[0] = '\0';
    S->dx_call[0] = S->dx_grid[0] = S->pending_call[0] = S->tx_text[0] = '\0';
    S->tx_selection = mode == MODE_JS8 ? FT8_TX_FREE : FT8_TX_CQ;
    S->full_enabled = 0u;
    S->full_count = 0u;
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
    K->radio.set_freq_hz(0u, BANDS[S->mode][idx].hz);
    K->radio.set_mode(0u, FXP_MODE_DATA_U);
    K->radio.set_filter_hz(3000u);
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
    S->ui_dirty = 1u;
}

void ft8_app_cycle_page_list(int col_or_wide)
{
    if (S->cfg.view_mode == 0u && (col_or_wide == 0 || col_or_wide == 1)) {
        uint8_t pages = (S->slot_total[col_or_wide] + FT8_SPLIT_ROWS - 1u) / FT8_SPLIT_ROWS;
        if (pages > 1u) S->slot_page[col_or_wide] = (uint8_t)((S->slot_page[col_or_wide] + 1u) % pages);
    } else {
        uint8_t pages = (S->wide_count + FT8_WIDE_ROWS - 1u) / FT8_WIDE_ROWS;
        if (pages > 1u) S->wide_page = (uint8_t)((S->wide_page + 1u) % pages);
    }
    S->ui_dirty = 1u;
}

static void finish_tx_stop(void)
{
    int tst = K->audio.tx_state();
    if (tst != FXP_TX_STATE_IDLE)
        K->audio.tx_end();
    if (S->tx_split_active) {
        K->radio.set_split_hz(0, S->tx_split_rx_hz);
        S->tx_split_active = 0u;
    }
    __atomic_store_n(&S->tx_phase, FT8_TX_IDLE, __ATOMIC_RELEASE);
    S->ui_dirty = 1u;
}

void ft8_app_halt_tx(void)
{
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
        if (K->radio.set_split_hz(1, tx_vfo) != 0) {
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

void ft8_app_arm_tx(unsigned sel)
{
    if (sel >= FT8_TX_MESSAGES || S->tx_phase == FT8_TX_SENDING || S->tx_phase == FT8_TX_DRAINING)
        return;
    if (S->mode == MODE_JS8 && sel != FT8_TX_FREE)
        return;
    char text[FT8_MESSAGE_CHARS];
    ft8_app_build_std_msg(sel, text, sizeof(text));
    if (S->mode == MODE_JS8) {
        uint8_t tones[JS8_TX_FRAMES][FT8_TX_SYMBOLS];
        int count = js8_encode_text(text, tones);
        if (count < 0) {
            ft8_app_toast("ENTER VALID JS8 TEXT", 1500u);
            return;
        }
        fxp_rt_memcpy(S->js8_tx_tones, tones, (unsigned)count * FT8_TX_SYMBOLS);
        S->js8_tx_frames = (uint8_t)count;
        S->js8_tx_frame = 0u;
        S->js8_tx_offset_hz = S->cfg.tx_offset_hz;
    } else {
        if (ft8_dsp_tx_encode(S->mode, text, sel == FT8_TX_FREE, S->tx_tones) != 0) {
            ft8_app_toast("INVALID TX MESSAGE", 1500u);
            return;
        }
    }
    S->tx_selection = (uint8_t)sel;
    fxp_rt_strlcpy(S->tx_text, text, sizeof(S->tx_text));
    __atomic_store_n(&S->tx_phase, FT8_TX_ARMED, __ATOMIC_RELEASE);
    S->tx_arm_ms = K->time.now_ms();
    S->ui_dirty = 1u;
}

void ft8_app_on_row_select(const struct ft8_rx_row *row, int auto_trigger)
{
    if (!row) return;
    S->rx_offset_hz = row->frequency_hz;
    if (!S->cfg.tx_hold)
        S->cfg.tx_offset_hz = row->frequency_hz;
    S->cfg.tx_slot = (uint8_t)(row->slot_parity ^ 1u);
    if (S->mode == MODE_JS8) {
        fxp_rt_strlcpy(S->js8_detail, row->text, sizeof(S->js8_detail));
        S->ui_dirty = 1u;
        return;
    }
    char sender[14];
    size_t i = 0u;
    const char *p = row->text + row->sender;
    while (*p && *p != ' ' && i + 1u < sizeof(sender))
        sender[i++] = *p++;
    sender[i] = '\0';

    if (sender[0] && fxp_rt_strcmp(sender, S->cfg.my_call) != 0)
        fxp_rt_strlcpy(S->dx_call, sender, sizeof(S->dx_call));

    S->tx_report = (uint8_t)(row->snr_db + FT8_REPORT_BIAS);

    if (auto_trigger) {
        if (row->is_cq) {
            ft8_app_arm_tx(FT8_TX_1);
        } else if (row->has_my) {
            fxp_rt_strlcpy(S->pending_call, S->dx_call, sizeof(S->pending_call));
            format_signed_rst((int8_t)(S->tx_report - FT8_REPORT_BIAS), S->pending_rst_sent, sizeof(S->pending_rst_sent));
            format_signed_rst(row->snr_db, S->pending_rst_rcvd, sizeof(S->pending_rst_rcvd));
            ft8_app_arm_tx(FT8_TX_2);
        } else {
            ft8_app_arm_tx(FT8_TX_1);
        }
    } else {
        S->ui_dirty = 1u;
    }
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

    uint8_t col = parity & 1u;
    if (first_batch) {
        S->slot_total[col] = 0u;
        S->slot_page[col] = 0u;
        S->slot_dt_sum = 0;
        S->slot_dt_cnt = 0u;
    }
    for (size_t i = 0u; i < n && S->slot_total[col] < FT8_MAX_RESULTS; ++i) {
        struct ft8_rx_row r = S->rx_tmp_rows[i];
        r.has_my = S->cfg.my_call[0] && fxp_rt_strstr(r.text, S->cfg.my_call) != NULL;

        char call[14];
        size_t j = 0u;
        const char *cp = r.text + r.sender;
        while (*cp && *cp != ' ' && j + 1u < sizeof(call)) call[j++] = *cp++;
        call[j] = '\0';
        r.worked = S->mode != MODE_JS8 && call[0] ? (uint8_t)ft8_log_is_worked(call, rs.vfo_a_hz) : 0u;

        S->slot_rows[col][S->slot_total[col]++] = r;
        if (S->wide_count < FT8_MAX_RESULTS * 2)
            S->wide_rows[S->wide_count++] = r;
        else {
            fxp_rt_memmove(&S->wide_rows[0], &S->wide_rows[1], (FT8_MAX_RESULTS * 2 - 1) * sizeof(struct ft8_rx_row));
            S->wide_rows[FT8_MAX_RESULTS * 2 - 1] = r;
        }
        S->slot_dt_sum += r.dt_ms;
        S->slot_dt_cnt++;

        if (r.has_my && S->pending_call[0] && fxp_rt_strcmp(call, S->pending_call) == 0 &&
            (fxp_rt_strstr(r.text, "RR73") || fxp_rt_strstr(r.text, "RRR") || fxp_rt_strstr(r.text, " 73"))) {
            ft8_log_record_qso(S->pending_call, S->dx_grid, rs.vfo_a_hz,
                               S->pending_rst_sent, S->pending_rst_rcvd, rs.tx_power_deciwatts, S->cfg.my_grid);
            S->pending_call[0] = '\0';
        }
    }
    if (S->slot_dt_cnt > 0u) {
        S->avg_dt_ms = (int16_t)(S->slot_dt_sum / (int32_t)S->slot_dt_cnt);
        S->has_avg_dt = 1u;
    }
    S->ui_dirty = 1u;
}

static void trigger_decode_job(void)
{
    if (ft8_dsp_prepare_decode(S->dsp, S->slot_parity) != 0)
        return;
    S->slot_sealed = 1u;
    if (S->dec_task >= 0 && S->dec_flg > 0) {
        __atomic_store_n(&S->dec_pending, 1u, __ATOMIC_RELEASE);
        K->rtos.flg_set(S->dec_flg, FT8_DEC_FLG_WAKE);
    } else {
        ft8_dsp_run_decode(S->dsp, &S->stop_req);
        __atomic_fetch_add(&S->decode_runs, 1u, __ATOMIC_RELEASE);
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

static void process_input_events(const struct fxp_v2_ctx *k)
{
    struct fxp_input_event ev;
    while (k->input.poll(&ev)) {
        if (ev.type == FXP_IN_KEY && ev.action == FXP_KEY_PRESS) {
            if (ev.code == FXP_KEY_BACK) {
                if (S->js8_detail[0]) {
                    S->js8_detail[0] = '\0';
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
            }
        } else if (ev.type == FXP_IN_DIAL && (ev.code == FXP_DIAL_SUB || ev.code == FXP_DIAL_MAIN)) {
            int32_t hz = (int32_t)S->rx_offset_hz + (int32_t)ev.delta * (S->fast_step ? 50 : 10);
            if (hz < 200) hz = 200;
            if (hz > 2800) hz = 2800;
            S->rx_offset_hz = (uint16_t)hz;
            if (!S->cfg.tx_hold)
                S->cfg.tx_offset_hz = (uint16_t)hz;
            S->ui_dirty = 1u;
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

    if (slot != S->last_slot) {
        if (slot == S->last_slot + 1u && !S->slot_sealed && !ft8_dsp_worker_busy(S->dsp))
            trigger_decode_job();
        S->last_slot = slot;
        S->slot_parity = parity;
        S->slot_sealed = 0u;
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

    if (ft8_dsp_slot_ready(S->dsp) && !S->slot_sealed && !ft8_dsp_worker_busy(S->dsp))
        trigger_decode_job();

    ingest_decoded_results();

    uint8_t phase = __atomic_load_n(&S->tx_phase, __ATOMIC_ACQUIRE);
    uint32_t tx_timeout_ms = mode->symbols * mode->symbol_samples / 8u + 2000u;
    if ((phase == FT8_TX_SENDING || phase == FT8_TX_DRAINING) &&
        (int32_t)(now_ms - S->tx_start_ms) >= (int32_t)tx_timeout_ms) {
        ft8_app_halt_tx();
        ft8_app_toast("TX TIMEOUT", 1500u);
    } else if (phase == FT8_TX_DRAINING) {
        int tst = k->audio.tx_state();
        if (tst == FXP_TX_STATE_IDLE || tst == FXP_TX_STATE_FAULT) {
            int next_js8 = S->mode == MODE_JS8 && tst == FXP_TX_STATE_IDLE &&
                           S->tx_pcm_size == S->tx_pcm_sent && ft8_dsp_tx_done(S->dsp) &&
                           S->js8_tx_frame + 1u < S->js8_tx_frames;
            finish_tx_stop();
            if (next_js8) {
                ++S->js8_tx_frame;
                __atomic_store_n(&S->tx_phase, FT8_TX_ARMED, __ATOMIC_RELEASE);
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
    S->focus_row = -1;
    S->align_last_rem_s = -1;
    S->running = 1u;
    S->ui_dirty = 1u;
    ft8_log_refresh_recent();
    ft8_resync_slot_after_clock_change();

    k->input.set_key_passthrough(FXP_KEY_SDX, 1);
    k->input.set_key_passthrough(FXP_KEY_PWR_LOCK, 1);
    k->audio.set_sample_rate(FT8_SAMPLE_RATE);
    k->radio.set_mode(0u, FXP_MODE_DATA_U);
    k->radio.set_filter_hz(3000u);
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
            k->radio.set_split_hz(0, S->tx_split_rx_hz);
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
    return S->slot_total[col];
}

int ft8_sim_decode_row(int col, unsigned idx, char *out_text, size_t cap, int *out_snr, unsigned *out_hz)
{
    if (!S || col < 0 || col > 1 || idx >= S->slot_total[col]) return -1;
    const struct ft8_rx_row *r = &S->slot_rows[col][idx];
    if (out_text && cap) fxp_rt_strlcpy(out_text, r->text, cap);
    if (out_snr) *out_snr = r->snr_db;
    if (out_hz) *out_hz = r->frequency_hz;
    return 0;
}

unsigned ft8_sim_rx_hz(void)         { return S ? (unsigned)S->rx_offset_hz : 0u; }
unsigned ft8_sim_tx_hz(void)         { return S ? (unsigned)S->cfg.tx_offset_hz : 0u; }
int      ft8_sim_cur_page(void)      { return S ? (int)S->cur_page : 0; }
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
int      ft8_sim_worked_check(const char *call, uint64_t freq_hz) { return ft8_log_is_worked(call, freq_hz); }
#endif
