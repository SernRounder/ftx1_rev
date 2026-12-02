#include "aprs.h"

enum {
    AUDIO_FRESH_MS = 350,
    TX_CLEAR_TIMEOUT_MS = 8000,
    PTT_TIMEOUT_MS = 900,
};

static void decoded(const uint8_t *frame, size_t size, void *user)
{
    struct aprs_app *s = user;
    if (size == s->recent_len && s->now - s->recent_ms <= 350u &&
        !fxp_rt_memcmp(s->recent, frame, size))
        return;
    struct aprs_row *row = &s->rows[s->next_row];
    if (!aprs_parse(frame, size, &row->packet))
        return;
    fxp_rt_memcpy(s->recent, frame, size);
    s->recent_len = size;
    s->recent_ms = s->now;
    struct fxp_time_sync ts;
    if (s->k->time.get_utc_sync(&ts) == 0) {
        unsigned sec = (unsigned)((ts.utc_us / 1000000ull) % 86400u);
        fxp_rt_snprintf(row->time, sizeof(row->time), "%02u:%02u:%02u",
                        sec / 3600u, (sec / 60u) % 60u, sec % 60u);
    } else {
        fxp_rt_strlcpy(row->time, "--:--:--", sizeof(row->time));
    }
    s->next_row = (s->next_row + 1u) % APRS_HISTORY;
    if (s->row_count < APRS_HISTORY)
        ++s->row_count;
    if (s->scroll && s->scroll + APRS_ROWS < s->row_count)
        ++s->scroll;
    ++s->received;
    s->dirty = 1;
}

void aprs_status(struct aprs_app *s, const char *text)
{
    if (s->status != text) {
        s->status = text;
        s->dirty = 1;
    }
}

static void reset_rx(struct aprs_app *s)
{
    aprs_rx_reset(&s->rx, decoded, s);
    s->audio_seen = s->rx_seen = s->clear_seen = 0;
    s->recent_len = 0;
}

static void drain_old_rx(struct aprs_app *s)
{
    for (unsigned i = 0; i < 8; ++i)
        if (!s->k->audio.rx_read(s->pcm_rx, APRS_RX_BLOCK, NULL, NULL))
            break;
}

static void poll_rx(struct aprs_app *s)
{
    int was_busy = aprs_rx_busy(&s->rx);
    for (unsigned i = 0; i < 4; ++i) {
        uint32_t first, irq_us;
        size_t n = s->k->audio.rx_read(s->pcm_rx, APRS_RX_BLOCK, &first, &irq_us);
        if (!n)
            break;
        if (s->rx_seen && first != s->next_sample)
            reset_rx(s);
        s->rx_seen = s->audio_seen = 1;
        s->next_sample = first + (uint32_t)n;
        s->last_audio_ms = s->now;
        s->random ^= irq_us;
        aprs_rx_feed(&s->rx, s->pcm_rx, n);
        /* A signal that ended within this drain also invalidates the clear timer. */
        if (aprs_rx_busy(&s->rx))
            s->clear_seen = 0;
    }
    if (was_busy != aprs_rx_busy(&s->rx))
        s->dirty = 1;
}

static int ssb(const struct fxp_radio_state *r)
{
    return r->mode == FXP_MODE_USB || r->mode == FXP_MODE_LSB;
}

static int same_channel(const struct aprs_app *s)
{
    const struct fxp_radio_state *r = &s->radio;
    return !r->tx_inhibited && !r->split_enabled && r->active_vfo == 0 &&
           r->vfo_a_hz == s->tx_hz && r->tx_vfo_hz == s->tx_hz && r->mode == s->tx_mode;
}

void aprs_set_preset(struct aprs_app *s, unsigned preset)
{
    s->k->radio.get_state(&s->radio);
    if (s->radio.is_tx || s->radio.active_vfo != 0) {
        aprs_status(s, "Select VFO A in RX to tune");
        return;
    }
    uint32_t hz = preset ? 10151000u : 10147600u;
    if (fxp_cat_set_freq_hz(s->k, 0, hz) ||
        fxp_cat_set_mode(s->k, 0, preset ? FXP_MODE_LSB : FXP_MODE_USB) ||
        fxp_cat_set_filter_hz(s->k, 2700u)) {
        aprs_status(s, "Tuning request failed");
        return;
    }
    drain_old_rx(s);
    reset_rx(s);
    s->k->radio.get_state(&s->radio);
    aprs_status(s, preset ? "Tuned to 10.1510 MHz LSB" : "Tuned to 10.1476 MHz USB");
    s->dirty = 1;
}

void aprs_preview(struct aprs_app *s)
{
    const char *error;
    s->tx_len = aprs_build(&s->draft, s->tx_frame, &error);
    if (!s->tx_len || !aprs_parse(s->tx_frame, s->tx_len, &s->preview)) {
        aprs_status(s, error ? error : "Invalid APRS packet");
        return;
    }
    s->k->radio.get_state(&s->radio);
    s->tx_hz = s->radio.vfo_a_hz;
    s->tx_mode = s->radio.mode;
    s->page = PAGE_PREVIEW;
    aprs_status(s, "Review packet and dial frequency");
    s->dirty = 1;
}

void aprs_queue(struct aprs_app *s)
{
    s->k->radio.get_state(&s->radio);
    if (!same_channel(s) || !ssb(&s->radio) || s->tx_hz < 1800000u || s->tx_hz >= 30000000u ||
        s->radio.is_tx || !s->k->audio.tx_available()) {
        aprs_status(s, "TX requires VFO A, HF USB/LSB, simplex and previewed frequency");
        return;
    }
    if (!aprs_tx_prepare(&s->tx, s->tx_frame, s->tx_len)) {
        aprs_status(s, "Packet is too long");
        return;
    }
    s->tx_state = TX_WAIT_CLEAR;
    s->tx_at = s->now;
    s->clear_seen = 0;
    s->random = (s->random ^ s->next_sample ^ s->now) * 1664525u + 1013904223u;
    s->wait_ms = 120u + ((s->random >> 24) % 160u);
    aprs_status(s, "Listening before TX");
}

static void return_to_rx(struct aprs_app *s, const char *status)
{
    s->tx_state = TX_IDLE;
    reset_rx(s);
    drain_old_rx(s);
    s->k->audio.rx_enable(1, 0, 0);
    s->page = PAGE_COMPOSE;
    aprs_status(s, status);
    s->dirty = 1;
}

static void stop_tx(struct aprs_app *s, const char *status)
{
    if (s->tx_state == TX_WAIT_CLEAR) {
        s->tx_state = TX_IDLE;
        s->page = PAGE_COMPOSE;
    } else if (s->tx_state != TX_IDLE && s->tx_state != TX_STOPPING) {
        s->k->audio.tx_abort();
        s->tx_state = TX_STOPPING;
        s->tx_at = s->now;
    }
    aprs_status(s, status);
    s->dirty = 1;
}

static void wait_for_clear(struct aprs_app *s)
{
    if (!same_channel(s) || s->radio.is_tx) {
        stop_tx(s, "TX cancelled: radio changed");
        return;
    }
    if (s->now - s->tx_at >= TX_CLEAR_TIMEOUT_MS) {
        stop_tx(s, "TX timed out waiting for clear RX audio");
        return;
    }
    if (!s->audio_seen || s->now - s->last_audio_ms > AUDIO_FRESH_MS || aprs_rx_busy(&s->rx)) {
        s->clear_seen = 0;
        aprs_status(s, aprs_rx_busy(&s->rx) ? "Busy channel. Waiting..." : "Waiting for RX audio");
        return;
    }
    aprs_status(s, "Listening before TX");
    if (!s->clear_seen) {
        s->clear_seen = 1;
        s->clear_at = s->now;
        return;
    }
    if (s->now - s->clear_at < s->wait_ms)
        return;

    s->tx_lease_ms = s->tx.count * 1000u / APRS_BAUD + 1800u;
    const struct fxp_tx_params params = {.ptt_lead_ms = 40, .max_lease_ms = s->tx_lease_ms};
    if (s->k->audio.tx_start(&params, 0, 0)) {
        stop_tx(s, "TX start failed");
        return;
    }
    s->k->audio.rx_enable(0, 0, 0);
    s->tx_state = TX_WAIT_PTT;
    s->tx_pending = s->tx_written = 0;
    s->tx_at = s->now;
    aprs_status(s, "Waiting for PTT");
}

static void send_audio(struct aprs_app *s)
{
    const struct fxp_audio_ops *audio = &s->k->audio;
    for (unsigned block = 0; block < 8; ++block) {
        if (s->tx_written == s->tx_pending) {
            s->tx_written = 0;
            s->tx_pending = aprs_tx_pull(&s->tx, s->pcm_tx, APRS_TX_BLOCK);
            if (!s->tx_pending) {
                if (audio->tx_end() != 0) {
                    stop_tx(s, "Could not finish TX");
                    return;
                }
                s->tx_state = TX_DRAIN;
                aprs_status(s, "Finishing TX");
                return;
            }
        }
        size_t n = s->tx_pending - s->tx_written;
        size_t space = audio->tx_space();
        if (n > space)
            n = space;
        if (!n)
            return;
        n = audio->tx_write(s->pcm_tx + s->tx_written, n);
        if (!n)
            return;
        s->tx_written += n;
    }
}

static void poll_tx(struct aprs_app *s)
{
    s->k->radio.get_state(&s->radio);
    if (s->tx_state == TX_WAIT_CLEAR) {
        wait_for_clear(s);
        return;
    }
    const struct fxp_audio_ops *audio = &s->k->audio;
    int state = audio->tx_state();
    if (s->tx_state == TX_STOPPING) {
        if (!s->radio.is_tx && (state == FXP_TX_STATE_IDLE || audio->tx_available() ||
                                s->now - s->tx_at >= 1500u))
            return_to_rx(s, s->status);
        return;
    }
    if (!same_channel(s) || state == FXP_TX_STATE_FAULT || s->now - s->tx_at >= s->tx_lease_ms) {
        stop_tx(s, "TX stopped: changed radio, timeout or RF fault");
        return;
    }
    if (state == FXP_TX_STATE_IDLE && !s->radio.is_tx) {
        return_to_rx(s, s->tx_state == TX_DRAIN ? "Packet transmitted" : "TX interrupted");
        return;
    }
    if (s->tx_state == TX_DRAIN)
        return;
    if (state != FXP_TX_STATE_KEYED || !s->radio.is_tx) {
        if (s->tx_state == TX_SENDING || s->now - s->tx_at >= PTT_TIMEOUT_MS)
            stop_tx(s, "PTT unavailable or lost");
        return;
    }

    struct fxp_audio_info info;
    audio->get_stream_info(&info);
    if (s->tx_state == TX_WAIT_PTT) {
        s->tx_state = TX_SENDING;
        s->underruns = info.tx_underruns;
        aprs_status(s, "Sending APRS");
    } else if (info.tx_underruns != s->underruns) {
        stop_tx(s, "TX audio underrun");
        return;
    }
    send_audio(s);
}

void aprs_back(struct aprs_app *s)
{
    if (s->tx_state != TX_IDLE) {
        if (s->tx_state != TX_STOPPING)
            stop_tx(s, "TX cancelled");
    } else if (s->page == PAGE_MONITOR) {
        s->done = 1;
    } else if (s->page == PAGE_KEYBOARD || s->page == PAGE_PREVIEW) {
        s->page = PAGE_COMPOSE;
        aprs_status(s, NULL);
    } else {
        s->page = PAGE_MONITOR;
        aprs_status(s, NULL);
    }
    s->dirty = 1;
}

static void poll_input(struct aprs_app *s)
{
    struct fxp_input_event e;
    for (unsigned i = 0; i < 32 && !s->done && s->k->input.poll(&e) > 0; ++i) {
        if (e.type == FXP_IN_TOUCH && e.action == FXP_TOUCH_DOWN) {
            s->touch_x = e.x;
            s->touch_y = e.y;
            s->touch_down = 1;
        } else if (e.type == FXP_IN_TOUCH && e.action == FXP_TOUCH_UP && s->touch_down) {
            s->touch_down = 0;
            int dx = e.x - s->touch_x, dy = e.y - s->touch_y;
            if ((unsigned)(dx + 18) <= 36u && (unsigned)(dy + 18) <= 36u)
                aprs_touch(s, e.x, e.y);
        } else if (e.type == FXP_IN_KEY && e.code == FXP_KEY_BACK && e.action == FXP_KEY_PRESS) {
            s->touch_down = 0;
            aprs_back(s);
        } else if (e.type == FXP_IN_DIAL && e.code == FXP_DIAL_SUB && s->page == PAGE_MONITOR) {
            aprs_scroll(s, e.delta);
        }
    }
}

static struct aprs_app *allocate_app(const struct fxp_v2_ctx *k)
{
    for (size_t i = 0; i < k->mem_count; ++i) {
        const struct fxp_mem_span *span = &k->mem[i];
        if (!(span->flags & (FXP_MEM_FAST_SRAM | FXP_MEM_EXTRA_VRAM)) || !span->base)
            continue;
        uintptr_t start = (uintptr_t)span->base;
        size_t align = (size_t)(-start & 31u);
        if (align <= span->bytes && sizeof(struct aprs_app) <= span->bytes - align) {
            struct aprs_app *s = (void *)(start + align);
            fxp_rt_memset(s, 0, sizeof(*s));
            return s;
        }
    }
    return NULL;
}

#if defined(FXP_APRS_SIM)
static struct aprs_app *sim_app;
const char *aprs_sim_monitor(void)
{
    return sim_app && sim_app->row_count ?
           sim_app->rows[(sim_app->next_row + APRS_HISTORY - 1u) % APRS_HISTORY].packet.line : "";
}

const char *aprs_sim_status(void)
{
    return sim_app && sim_app->status ? sim_app->status : "";
}

uint32_t aprs_sim_count(void)
{
    return sim_app ? sim_app->received : 0;
}
#endif

static int aprs_main(const struct fxp_v2_ctx *k)
{
    if (!k || k->abi_version != FXP_ABI_VERSION || k->struct_size < sizeof(*k))
        return -1;
    struct aprs_app *s = allocate_app(k);
    if (!s || k->audio.set_sample_rate(APRS_RATE) != 0)
        return -1;
    s->k = k;
    k->radio.get_state(&s->radio);
    if (aprs_call_valid(s->radio.my_call) && fxp_rt_strncmp(s->radio.my_call, "N0CALL", 6))
        fxp_rt_strlcpy(s->draft.source, s->radio.my_call, sizeof(s->draft.source));
    reset_rx(s);
    k->input.set_dial_passthrough(FXP_DIAL_MAIN, 1);
    k->audio.rx_enable(1, 0, 0);
    s->now = k->time.now_ms();
    s->draw_ms = s->radio_ms = s->now - 120u;
    s->dirty = 1;
#if defined(FXP_APRS_SIM)
    sim_app = s;
#endif
    while (!s->done && !k->exit_requested()) {
        k->pump();
        s->now = k->time.now_ms();
        if (s->now - s->radio_ms >= 120u) {
            struct fxp_radio_state next;
            k->radio.get_state(&next);
            if (next.vfo_a_hz != s->radio.vfo_a_hz || next.mode != s->radio.mode ||
                next.active_vfo != s->radio.active_vfo) {
                if (s->tx_state <= TX_WAIT_CLEAR) {
                    drain_old_rx(s);
                    reset_rx(s);
                }
                s->dirty = 1;
            }
            s->radio = next;
            s->radio_ms = s->now;
        }
        if (s->tx_state <= TX_WAIT_CLEAR)
            poll_rx(s);
        poll_input(s);
        if (s->done || k->exit_requested())
            break;
        if (s->tx_state != TX_IDLE)
            poll_tx(s);
        if (s->dirty && s->now - s->draw_ms >= 65u)
            aprs_draw(s);
        k->rtos.delay_ms(8u);
    }
#if defined(FXP_APRS_SIM)
    sim_app = NULL;
#endif
    k->input.set_dial_passthrough(FXP_DIAL_MAIN, 0);
    k->audio.rx_enable(0, 0, 0);
    if (s->tx_state >= TX_WAIT_PTT) {
        k->audio.tx_abort();
        for (unsigned i = 0; i < 120; ++i) {
            k->pump();
            k->radio.get_state(&s->radio);
            if (!s->radio.is_tx && (k->audio.tx_state() == FXP_TX_STATE_IDLE ||
                                    k->audio.tx_available()))
                break;
            k->rtos.delay_ms(10u);
        }
    }
    return 0;
}

FXP_DECLARE_PLUGIN(aprs_main);
