#include "sstv_app.h"

const struct fxp_v2_ctx *K;

static const struct {
    uint32_t hz;
    uint8_t mode;
    const char *label;
} SSTV_QSY[] = {
    {  3730000u, FXP_MODE_LSB, "80m 3.730 LSB" },
    {  7171000u, FXP_MODE_LSB, "40m 7.171 LSB" },
    { 14230000u, FXP_MODE_USB, "20m 14.230 USB" },
    { 21340000u, FXP_MODE_USB, "15m 21.340 USB" },
    { 28680000u, FXP_MODE_USB, "10m 28.680 USB" },
    { 50950000u, FXP_MODE_USB, "6m 50.950 USB" },
    {144500000u, FXP_MODE_FM,  "2m 144.500 FM" },
    {145800000u, FXP_MODE_FM,  "ISS 145.80 FM" },
};

const char *sstv_qsy_label(unsigned idx)
{
    return SSTV_QSY[idx].label;
}

void sstv_qsy(struct sstv_app *s, unsigned idx)
{
    int freq = fxp_cat_set_freq_hz(K, 0u, SSTV_QSY[idx].hz);
    int mode = fxp_cat_set_mode(K, 0u, SSTV_QSY[idx].mode);
    fxp_cat_set_filter_hz(K, 2700u);
    s->status = freq == 0 && mode == 0 ? SSTV_QSY[idx].label : "Tuning failed";
    s->page = SSTV_OPERATE;
}

void sstv_reset_config(struct sstv_app *s)
{
    fxp_rt_memset(&s->cfg, 0, sizeof(s->cfg));
    s->cfg.magic = SSTV_APP_MAGIC;
    s->cfg.late_lock = 1u;
    s->cfg.tx_confirm = 1u;
    s->cfg.overlay_en = 1u;
    fxp_rt_strlcpy(s->cfg.overlay_text, "CQ DE N0CALL", sizeof(s->cfg.overlay_text));
}

static int clip(int value, int min, int max)
{
    return value < min ? min : (value > max ? max : value);
}

void sstv_apply_dsp_cfg(struct sstv_app *s)
{
    sstv_dsp_rx_set_mode_filter(&s->rx, s->cfg.rx_mode_idx);
    sstv_dsp_rx_set_late_lock(&s->rx, s->cfg.late_lock);
    sstv_dsp_rx_set_afc(&s->rx, s->cfg.afc_fixed, s->cfg.afc_manual_hz);
    sstv_dsp_rx_set_slant(&s->rx, s->cfg.slant_ppm);
}

void sstv_adjust_afc(struct sstv_app *s, int delta_hz)
{
    s->cfg.afc_fixed = 1u;
    s->cfg.afc_manual_hz = (int16_t)clip(s->cfg.afc_manual_hz + delta_hz, -400, 400);
    sstv_apply_dsp_cfg(s);
}

void sstv_clear_rx(struct sstv_app *s)
{
    sstv_dsp_rx_reset(&s->rx);
    s->rx_img = s->rx_write = NULL;
    s->rx_complete = s->rx_partial = s->rx_late = 0u;
    s->autosave_pending = 0u;
    s->rx_lines_decoded = 0u;
}

static void on_rx_line(uint16_t line, const uint8_t *rgb, uint32_t flags, void *arg)
{
    struct sstv_app *s = arg;
    if (flags & SSTV_FLAG_FRAME_START) {
        uint8_t mode = s->rx.mode_id;
        uint16_t w = sstv_mode_width_from_id(mode);
        uint16_t h = sstv_mode_height_from_id(mode);
        s->rx_write = sstv_ensure_img_buf(s, 0, w, h);
        if (!s->rx_write) {
            s->status = "Image buffer is busy";
            s->dirty = 1u;
            return;
        }
        sstv_fill_img_black(s->rx_write, w, h);
        s->rx_mode_id = mode;
        s->rx_lines_decoded = 0u;
        s->rx_complete = s->rx_partial = 0u;
        s->autosave_pending = 0u;
        s->rx_late = (flags & SSTV_FLAG_LATE_LOCK) != 0u;
        if (s->page == SSTV_OPERATE)
            s->view_is_tx = 0u;
    }
    if (!s->rx_write)
        return;

    if (rgb && line < s->rx_img_h) {
        sstv_dsp_rgb888_to_rgb565(rgb, s->rx_write + (size_t)line * s->rx_img_w, s->rx_img_w);
        s->rx_lines_decoded = (uint16_t)(line + 1u);
    }
    if (flags & (SSTV_FLAG_FRAME_PARTIAL | SSTV_FLAG_FRAME_DONE)) {
        s->rx_complete = (flags & SSTV_FLAG_FRAME_DONE) != 0u;
        s->rx_partial = !s->rx_complete;
        s->rx_write = NULL;
        if (s->rx_complete && s->cfg.autosave)
            s->autosave_pending = 1u;
    }
    s->dirty = 1u;
}

void sstv_poll_rx(struct sstv_app *s)
{
    /* Bound each pass so PCM bursts cannot starve input or the link pump. */
    for (unsigned block = 0; block < 4u; ++block) {
        uint32_t first;
        size_t n = K->audio.rx_read(s->rx_pcm, SSTV_RX_BLK_SAMPLES, &first, NULL);
        if (n == 0u)
            return;
        if (s->rx_seq_valid && first < s->last_rx_sample)
            s->rx_sample_epoch += UINT64_C(1) << 32;
        s->last_rx_sample = first;
        s->rx_seq_valid = 1u;
        sstv_dsp_rx_feed(&s->rx, s->rx_pcm, n, s->rx_sample_epoch + first);
        sstv_scope_push(&s->scope, s->rx_pcm, n);
        s->pcm_active = 1u;
        s->dirty = 1u;
    }
}

static int tx_fetch_row(uint16_t row, uint8_t *rgb, void *arg)
{
    struct sstv_app *s = arg;
    unsigned w = s->tx.width;
    unsigned y = (unsigned)row * s->tx_img_h / s->tx.height;
    const uint16_t *src = s->tx_img + (size_t)y * s->tx_img_w;
    if (w == s->tx_img_w) {
        sstv_dsp_rgb565_to_rgb888(src, rgb, w);
    } else {
        for (unsigned x = 0; x < w; ++x)
            sstv_dsp_rgb565_to_rgb888(src + (x * s->tx_img_w) / w, rgb + x * 3u, 1u);
    }
    sstv_overlay_composite_row(s, row, (uint16_t)w, s->tx.height, rgb);
    return 0;
}

void sstv_stop_tx(struct sstv_app *s, const char *message)
{
    if (s->tx_phase == SSTV_TX_IDLE || s->tx_phase == SSTV_TX_STOPPING)
        return;
    K->audio.tx_abort();
    s->tx_phase = SSTV_TX_STOPPING;
    s->tx_stop_ms = K->time.now_ms();
    s->status = message;
    s->dirty = 1u;
}

void sstv_request_tx(struct sstv_app *s)
{
    if (!s->tx_img) {
        s->status = "Select a BMP or a test card";
        return;
    }
    if (s->cfg.tx_confirm) {
        s->confirm_parent = s->page;
        s->page = SSTV_CONFIRM;
    } else {
        sstv_start_tx(s);
    }
}

void sstv_start_tx(struct sstv_app *s)
{
    if (!s->tx_img || s->tx_phase != SSTV_TX_IDLE)
        return;
    if (s->save_task >= 0 || s->autosave_pending) {
        s->status = "Wait for BMP save";
        return;
    }
    struct fxp_radio_state radio;
    K->radio.get_state(&radio);
    if (radio.tx_inhibited || radio.is_tx || radio.mode == FXP_MODE_CW_L ||
        radio.mode == FXP_MODE_CW_U || !K->audio.tx_available()) {
        s->status = "TX unavailable. Check radio mode";
        return;
    }

    uint8_t mode = (uint8_t)(s->cfg.tx_mode_idx + 1u);
    const struct fxp_tx_params params = {
        .ptt_lead_ms = 30u,
        .max_lease_ms = sstv_mode_tx_lease_ms(mode),
    };
    sstv_dsp_tx_init(&s->tx, mode, tx_fetch_row, s);
    if (K->audio.tx_start(&params, 0, 0) != 0) {
        s->status = "TX start failed";
        return;
    }
    s->tx_phase = SSTV_TX_SENDING;
    K->audio.rx_enable(0, 0, 0);
    sstv_dsp_rx_flush(&s->rx);
    s->tx_keyed = s->tx_source_done = 0u;
    s->tx_lead_rem = s->tx_tail_rem = SSTV_SAMPLE_RATE / 10u;
    s->tx_pending = s->tx_written = 0u;
    s->tx_start_ms = K->time.now_ms();
    s->tx_lease_ms = params.max_lease_ms;
    s->tx_freq_hz = radio.tx_vfo_hz;
    s->tx_radio_mode = radio.mode;
    s->page = SSTV_OPERATE;
    s->view_is_tx = 1u;
    s->status = "Waiting for PTT";
    s->dirty = 1u;
}

static size_t tx_fill(struct sstv_app *s, size_t max)
{
    if (s->tx_lead_rem) {
        size_t n = s->tx_lead_rem < max ? s->tx_lead_rem : max;
        fxp_rt_memset(s->tx_pcm, 0, n * sizeof(*s->tx_pcm));
        s->tx_lead_rem -= (uint16_t)n;
        return n;
    }
    if (!s->tx_source_done) {
        size_t n = sstv_dsp_tx_pull(&s->tx, s->tx_pcm, max);
        if (n)
            return n;
        s->tx_source_done = 1u;
    }
    size_t n = s->tx_tail_rem < max ? s->tx_tail_rem : max;
    fxp_rt_memset(s->tx_pcm, 0, n * sizeof(*s->tx_pcm));
    s->tx_tail_rem -= (uint16_t)n;
    return n;
}

static void tx_to_rx(struct sstv_app *s)
{
    if (s->tx_phase == SSTV_TX_DRAINING)
        s->status = "SSTV TX complete";
    s->tx_phase = SSTV_TX_IDLE;
    s->view_is_tx = 0u;
    while (K->audio.rx_read(s->rx_pcm, SSTV_RX_BLK_SAMPLES, NULL, NULL) != 0u) {}
    K->audio.rx_enable(1, 0, 0);
    s->dirty = 1u;
}

static void poll_tx(struct sstv_app *s, uint32_t now)
{
    int state = K->audio.tx_state();
    struct fxp_radio_state radio;
    K->radio.get_state(&radio);
    if (s->tx_phase == SSTV_TX_STOPPING) {
        if (!radio.is_tx && (state == FXP_TX_STATE_IDLE ||
                            (state == FXP_TX_STATE_FAULT && K->audio.tx_available()) ||
                            now - s->tx_stop_ms >= 2000u))
            tx_to_rx(s);
        return;
    }
    if (state == FXP_TX_STATE_FAULT) {
        sstv_stop_tx(s, "SSTV TX fault");
        return;
    }
    if (state == FXP_TX_STATE_IDLE) {
        if (s->tx_phase != SSTV_TX_DRAINING)
            s->status = "SSTV TX interrupted";
        if (!radio.is_tx)
            tx_to_rx(s);
        return;
    }
    if (radio.tx_inhibited || radio.tx_vfo_hz != s->tx_freq_hz || radio.mode != s->tx_radio_mode ||
        now - s->tx_start_ms >= s->tx_lease_ms || (!s->tx_keyed && now - s->tx_start_ms >= 1000u)) {
        sstv_stop_tx(s, "SSTV TX stopped");
        return;
    }
    if (s->tx_phase != SSTV_TX_SENDING)
        return;
    if (state != FXP_TX_STATE_KEYED || !radio.is_tx) {
        if (s->tx_keyed)
            sstv_stop_tx(s, "SSTV PTT lost");
        return;
    }

    struct fxp_audio_info info;
    K->audio.get_stream_info(&info);
    if (s->tx_keyed && info.tx_underruns != s->tx_underruns) {
        sstv_stop_tx(s, "SSTV audio underrun");
        return;
    }
    for (unsigned block = 0; block < 8u; ++block) {
        size_t space = K->audio.tx_space();
        if (space == 0u)
            break;
        if (s->tx_written == s->tx_pending) {
            s->tx_written = 0u;
            s->tx_pending = tx_fill(s, space > SSTV_TX_BLK_SAMPLES ? SSTV_TX_BLK_SAMPLES : space);
            if (s->tx.aborted) {
                sstv_stop_tx(s, "SSTV image unavailable");
                return;
            }
            if (s->tx_pending == 0u) {
                K->audio.tx_end();
                s->tx_phase = SSTV_TX_DRAINING;
                s->status = "Finishing SSTV TX";
                s->dirty = 1u;
                return;
            }
        }
        size_t n = K->audio.tx_write(s->tx_pcm + s->tx_written, s->tx_pending - s->tx_written);
        if (!n)
            break;
        s->tx_written += n;
        if (!s->tx_keyed) {
            /* The DMA hook may see an empty queue between KEYED and our first write. */
            K->audio.get_stream_info(&info);
            s->tx_keyed = 1u;
            s->tx_underruns = info.tx_underruns;
            s->status = "Sending SSTV";
        }
        s->dirty = 1u;
    }
}

void sstv_back(struct sstv_app *s)
{
    if (s->tx_phase == SSTV_TX_STOPPING)
        s->done = 1u;
    else if (s->tx_phase != SSTV_TX_IDLE)
        sstv_stop_tx(s, "SSTV TX cancelled");
    else if (s->page == SSTV_CONFIRM)
        s->page = s->confirm_parent;
    else if (s->page == SSTV_FULLVIEW)
        s->page = s->full_parent;
    else if (s->page == SSTV_OVERLAY)
        s->page = SSTV_SETUP;
    else if (s->page != SSTV_OPERATE)
        s->page = SSTV_OPERATE;
    else
        s->done = 1u;
    s->dirty = 1u;
}

static void poll_input(struct sstv_app *s)
{
    struct fxp_input_event e;
    for (unsigned i = 0; !s->done && i < 32u && K->input.poll(&e) > 0; ++i) {
        if (e.type == FXP_IN_TOUCH) {
            if (e.action == FXP_TOUCH_DOWN) {
                s->touch_x = e.x;
                s->touch_y = e.y;
                s->touch_down = 1u;
            } else if (e.action == FXP_TOUCH_UP && s->touch_down) {
                s->touch_down = 0u;
                int dx = e.x - s->touch_x;
                int dy = e.y - s->touch_y;
                if (dx > -20 && dx < 20 && dy > -20 && dy < 20)
                    sstv_handle_touch(s, e.x, e.y);
            }
        } else if (e.type == FXP_IN_KEY && e.code == FXP_KEY_BACK && e.action == FXP_KEY_PRESS) {
            s->touch_down = 0u;
            sstv_back(s);
        } else if (e.type == FXP_IN_DIAL && e.code == FXP_DIAL_SUB && s->tx_phase == SSTV_TX_IDLE) {
            sstv_adjust_afc(s, e.delta * 10);
            s->dirty = 1u;
        }
    }
}

static void *take_span(struct fxp_mem_span *span, size_t bytes)
{
    uintptr_t addr = (uintptr_t)span->base;
    size_t padding = (size_t)(-addr & 31u);
    if (!addr || padding > span->bytes || bytes > span->bytes - padding)
        return NULL;
    span->base = (void *)(addr + padding + bytes);
    span->bytes -= padding + bytes;
    return (void *)(addr + padding);
}

static struct sstv_app *init_memory(const struct fxp_v2_ctx *k, size_t scope_bytes, void **scope_work)
{
    struct fxp_mem_span main = {0}, extra = {0}, fast = {0};
    for (size_t i = 0; i < k->mem_count; ++i) {
        const struct fxp_mem_span *mem = &k->mem[i];
        if (mem->flags & FXP_MEM_MAIN_VRAM)
            main = *mem;
        else if (mem->flags & FXP_MEM_EXTRA_VRAM)
            extra = *mem;
        else if (mem->flags & FXP_MEM_FAST_SRAM)
            fast = *mem;
    }
    uint16_t *large = take_span(&main, SSTV_LARGE_IMG_PX * sizeof(*large));
    uint16_t *small = take_span(&extra, SSTV_SMALL_IMG_PX * sizeof(*small));
    struct sstv_app *s = take_span(&fast, sizeof(*s));
    if (!s)
        s = take_span(&extra, sizeof(*s));
    if (!s || !small || !large)
        return NULL;
    if (scope_bytes) {
        *scope_work = take_span(&fast, scope_bytes);
        if (!*scope_work)
            *scope_work = take_span(&extra, scope_bytes);
    }
    fxp_rt_memset(s, 0, sizeof(*s));
    s->small_img = small;
    s->large_img = large;
    s->save_task = -1;
    return s;
}

static int sstv_main(const struct fxp_v2_ctx *k)
{
    if (!k || k->abi_version != FXP_ABI_VERSION || k->struct_size < sizeof(*k))
        return -1;

    size_t scope_bytes = 0;
    if (k->dsp.fft_r2c_init)
        k->dsp.fft_r2c_init(SSTV_FFT_N, NULL, &scope_bytes);
    void *scope_work = NULL;
    struct sstv_app *s = init_memory(k, scope_bytes, &scope_work);
    if (!s || k->audio.set_sample_rate(SSTV_SAMPLE_RATE) != 0)
        return -1;

    K = k;
    if (sstv_config_read(&s->cfg) != 0 ||
        s->cfg.rx_mode_idx >= SSTV_MODE_COUNT || s->cfg.tx_mode_idx >= SSTV_MODE_COUNT - 1u ||
        s->cfg.test_style > CARD_GRAY_RAMP || s->cfg.view_scale > SCALE_4_3)
        sstv_reset_config(s);
    s->cfg.overlay_text[SSTV_OVERLAY_MAX] = '\0';
    s->cfg.afc_manual_hz = (int16_t)clip(s->cfg.afc_manual_hz, -400, 400);
    s->cfg.slant_ppm = (int16_t)clip(s->cfg.slant_ppm, -5000, 5000);
    sstv_dsp_rx_init(&s->rx, on_rx_line, s);
    sstv_apply_dsp_cfg(s);
    sstv_scope_init(&s->scope, scope_work, scope_bytes);
    sstv_gen_test_card(s, s->cfg.test_style);

    fxp_cat_set_filter_hz(k, 2700u);
    k->input.set_dial_passthrough(FXP_DIAL_MAIN, 1);
    k->audio.rx_enable(1, 0, 0);
    s->dirty = 1u;
    s->last_draw_ms = k->time.now_ms() - 66u;
    while (!s->done && !k->exit_requested()) {
        k->pump();
        poll_input(s);
        if (s->done || k->exit_requested())
            break;
        uint32_t now = k->time.now_ms();
        if (s->tx_phase == SSTV_TX_IDLE)
            sstv_poll_rx(s);
        else
            poll_tx(s, now);
        sstv_bmp_poll_save(s, 0);
        if (s->autosave_pending && s->save_task < 0 && s->tx_phase == SSTV_TX_IDLE) {
            s->autosave_pending = 0u;
            if (sstv_bmp_save_rx(s) != 0)
                s->status = "Autosave unavailable";
        }
        if (s->dirty && now - s->last_draw_ms >= 66u)
            sstv_draw(s);
        k->rtos.delay_ms(10u);
    }

    k->audio.rx_enable(0, 0, 0);
    k->input.set_dial_passthrough(FXP_DIAL_MAIN, 0);
    if (s->tx_phase != SSTV_TX_IDLE) {
        sstv_stop_tx(s, "SSTV TX cancelled");
        /* Give the platform a bounded opportunity to return its DMA and release PTT. */
        uint32_t deadline = k->time.now_ms() + 1200u;
        for (unsigned i = 0; i < 120u && (int32_t)(k->time.now_ms() - deadline) < 0; ++i) {
            k->pump();
            if (k->audio.tx_state() == FXP_TX_STATE_IDLE || k->audio.tx_available())
                break;
            k->rtos.delay_ms(10u);
        }
    }
    sstv_bmp_poll_save(s, 1);
    if (s->tx_phase == SSTV_TX_IDLE)
        sstv_config_write(&s->cfg);
    K = NULL;
    return 0;
}

FXP_DECLARE_PLUGIN(sstv_main);
