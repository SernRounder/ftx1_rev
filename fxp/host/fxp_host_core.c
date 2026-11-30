#include "fxp_host_core.h"

/* ---- Freestanding utility helpers -------------------------------------- */

static void mem_zero(void *dst, size_t n)
{
    uint8_t *p = (uint8_t *)dst;
    while (n--)
        *p++ = 0u;
}

static void mem_copy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--)
        *d++ = *s++;
}

size_t fxp_strnlen(const char *s, size_t maxlen)
{
    size_t n = 0u;
    if (!s)
        return 0u;
    while (n < maxlen && s[n])
        ++n;
    return n;
}

void fxp_strlcpy(char *dst, const char *src, size_t cap)
{
    if (!dst || cap == 0u)
        return;
    size_t i = 0u;
    if (src) {
        while (i + 1u < cap && src[i]) {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

static int str_eq(const char *a, const char *b)
{
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

static int ends_with_ci(const char *name, const char *ext)
{
    size_t nl = fxp_strnlen(name, 128u);
    size_t el = fxp_strnlen(ext, 16u);
    if (el == 0u)
        return 1;
    if (nl < el)
        return 0;
    for (size_t i = 0u; i < el; ++i) {
        char a = name[nl - el + i];
        char b = ext[i];
        if (a >= 'a' && a <= 'z') a -= 32;
        if (b >= 'a' && b <= 'z') b -= 32;
        if (a != b)
            return 0;
    }
    return 1;
}

uint32_t fxp_crc32(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    while (len--) {
        crc ^= *p++;
        for (unsigned bit = 0u; bit < 8u; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static void fmt_i32(int32_t val, char *out, size_t cap)
{
    if (cap == 0u)
        return;
    char tmp[16];
    unsigned pos = 0u;
    uint32_t u = val < 0 ? (uint32_t)(-(int64_t)val) : (uint32_t)val;
    do {
        tmp[pos++] = (char)('0' + (u % 10u));
        u /= 10u;
    } while (u && pos < sizeof(tmp));
    size_t o = 0u;
    if (val < 0 && o + 1u < cap)
        out[o++] = '-';
    while (pos > 0u && o + 1u < cap)
        out[o++] = tmp[--pos];
    out[o] = '\0';
}

static void fmt_freq_mhz(uint64_t hz, char *out, size_t cap)
{
    if (cap < 16u)
        return;
    uint32_t mhz = (uint32_t)(hz / 1000000ull);
    uint32_t khz = (uint32_t)((hz / 1000ull) % 1000ull);
    uint32_t hzr = (uint32_t)(hz % 1000ull);
    char mbuf[8];
    fmt_i32((int32_t)mhz, mbuf, sizeof(mbuf));
    size_t p = 0u;
    for (size_t i = 0u; mbuf[i] && p + 10u < cap; ++i)
        out[p++] = mbuf[i];
    out[p++] = '.';
    out[p++] = (char)('0' + (khz / 100u) % 10u);
    out[p++] = (char)('0' + (khz / 10u) % 10u);
    out[p++] = (char)('0' + khz % 10u);
    out[p++] = '.';
    out[p++] = (char)('0' + (hzr / 100u) % 10u);
    out[p++] = (char)('0' + (hzr / 10u) % 10u);
    out[p++] = (char)('0' + hzr % 10u);
    out[p] = '\0';
}

static const char *mode_name(uint8_t mode)
{
    static const char *const names[] = {
        "LSB", "USB", "CW-L", "CW-U", "AM", "AM-N",
        "FM", "FM-N", "DATA-L", "DATA-U", "C4FM", "D-FM"
    };
    return mode < (sizeof(names) / sizeof(names[0])) ? names[mode] : "---";
}

static void fmt_with_template(const char *tmpl, int32_t v, const char *s, char *out, size_t cap)
{
    if (!tmpl || !tmpl[0]) {
        if (s && s[0])
            fxp_strlcpy(out, s, cap);
        else
            fmt_i32(v, out, cap);
        return;
    }
    int has_pct = 0;
    for (size_t i = 0u; tmpl[i]; ++i) {
        if (tmpl[i] == '%' && (tmpl[i + 1u] == 'd' || tmpl[i + 1u] == 's')) {
            has_pct = 1;
            break;
        }
    }
    if (!has_pct) {
        char num[16];
        fmt_i32(v, num, sizeof(num));
        size_t o = 0u;
        for (size_t i = 0u; num[i] && o + 1u < cap; ++i) out[o++] = num[i];
        if (o + 1u < cap) out[o++] = ' ';
        for (size_t i = 0u; tmpl[i] && o + 1u < cap; ++i) out[o++] = tmpl[i];
        out[o] = '\0';
        return;
    }
    size_t o = 0u;
    for (size_t i = 0u; tmpl[i] && o + 1u < cap; ++i) {
        if (tmpl[i] == '%' && tmpl[i + 1u] == 'd') {
            char num[16];
            fmt_i32(v, num, sizeof(num));
            for (size_t k = 0u; num[k] && o + 1u < cap; ++k) out[o++] = num[k];
            ++i;
        } else if (tmpl[i] == '%' && tmpl[i + 1u] == 's') {
            const char *txt = s ? s : "";
            for (size_t k = 0u; txt[k] && o + 1u < cap; ++k) out[o++] = txt[k];
            ++i;
        } else if (tmpl[i] == '%' && tmpl[i + 1u] == '%') {
            out[o++] = '%';
            ++i;
        } else {
            out[o++] = tmpl[i];
        }
    }
    out[o] = '\0';
}

static struct fxp_host_runtime *g_rt = NULL;
static struct fxp_host_api g_host_api;

static void reset_pools(struct fxp_host_runtime *rt)
{
    fxp_tlsf_init(&rt->pool_fast, rt->cfg_fast_base, rt->cfg_fast_cap);
    fxp_tlsf_init(&rt->pool_vram, rt->cfg_vram_base, rt->cfg_vram_cap);
    if (rt->cfg_extra_vram_base && rt->cfg_extra_vram_cap)
        fxp_tlsf_add_region(&rt->pool_vram, rt->cfg_extra_vram_base, rt->cfg_extra_vram_cap);
}

static void mark_dirty_full(struct fxp_host_runtime *rt)
{
    if (!rt)
        return;
    rt->dirty_ui = 1u;
    rt->dirty_full = 1u;
    rt->dirty_valid = 1u;
    rt->dirty_rect.x = 0;
    rt->dirty_rect.y = 0;
    rt->dirty_rect.w = FXP_SCREEN_W;
    rt->dirty_rect.h = FXP_SCREEN_H;
}

static void union_dirty_rect(struct fxp_host_runtime *rt, int x, int y, int w, int h)
{
    if (!rt || w <= 0 || h <= 0)
        return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w; if (x1 > FXP_SCREEN_W) x1 = FXP_SCREEN_W;
    int y1 = y + h; if (y1 > FXP_SCREEN_H) y1 = FXP_SCREEN_H;
    if (x0 >= x1 || y0 >= y1)
        return;
    rt->dirty_ui = 1u;
    if (rt->dirty_full)
        return;
    if (!rt->dirty_valid) {
        rt->dirty_valid = 1u;
        rt->dirty_rect.x = (int16_t)x0;
        rt->dirty_rect.y = (int16_t)y0;
        rt->dirty_rect.w = (int16_t)(x1 - x0);
        rt->dirty_rect.h = (int16_t)(y1 - y0);
        return;
    }
    int rx0 = rt->dirty_rect.x;
    int ry0 = rt->dirty_rect.y;
    int rx1 = rx0 + rt->dirty_rect.w;
    int ry1 = ry0 + rt->dirty_rect.h;
    if (x0 < rx0) rx0 = x0;
    if (y0 < ry0) ry0 = y0;
    if (x1 > rx1) rx1 = x1;
    if (y1 > ry1) ry1 = y1;
    rt->dirty_rect.x = (int16_t)rx0;
    rt->dirty_rect.y = (int16_t)ry0;
    rt->dirty_rect.w = (int16_t)(rx1 - rx0);
    rt->dirty_rect.h = (int16_t)(ry1 - ry0);
}

static const struct fxp_ui_page_def *find_page(const struct fxp_host_runtime *rt, uint16_t page_id)
{
    if (!rt->ui_hdr)
        return NULL;
    for (uint16_t i = 0u; i < rt->ui_hdr->page_count; ++i) {
        if (rt->ui_pages[i].page_id == page_id)
            return &rt->ui_pages[i];
    }
    return NULL;
}

static const struct fxp_ui_widget_def *find_widget(const struct fxp_host_runtime *rt, uint16_t widget_id)
{
    if (!rt->ui_hdr)
        return NULL;
    for (uint16_t i = 0u; i < rt->ui_hdr->widget_count; ++i) {
        if (rt->ui_widgets[i].widget_id == widget_id)
            return &rt->ui_widgets[i];
    }
    return NULL;
}

static uint16_t api_current_page(void)
{
    if (!g_rt || g_rt->page_depth == 0u)
        return 0u;
    return g_rt->page_stack[g_rt->page_depth - 1u];
}

static void resolve_ui_rects(struct fxp_host_runtime *rt, uint16_t page_id)
{
    if (!rt->ui_hdr)
        return;
    const struct fxp_ui_page_def *page = find_page(rt, page_id);
    int body_y = (page && (page->flags & FXP_PAGE_FLAG_HIDE_TOPBAR)) ? 0 : FXP_BODY_Y;
    int body_h = FXP_SCREEN_H - body_y -
                 ((page && (page->flags & FXP_PAGE_FLAG_HIDE_SOFTBAR)) ? 0 : FXP_SOFTBAR_H);

    uint16_t wc = rt->ui_hdr->widget_count;
    if (wc > FXP_HOST_MAX_WIDGETS)
        wc = FXP_HOST_MAX_WIDGETS;

    for (uint16_t i = 0u; i < wc; ++i) {
        const struct fxp_ui_widget_def *w = &rt->ui_widgets[i];
        struct fxp_rect parent_r = { 0, (int16_t)body_y, FXP_SCREEN_W, (int16_t)body_h };
        if (w->parent_id != 0u) {
            for (uint16_t j = 0u; j < i; ++j) {
                if (rt->ui_widgets[j].widget_id == w->parent_id) {
                    parent_r = rt->resolved_rects[j];
                    break;
                }
            }
        }
        int16_t rx = w->x >= 0 ? (int16_t)(parent_r.x + w->x) : parent_r.x;
        int16_t ry = w->y >= 0 ? (int16_t)(parent_r.y + w->y) : parent_r.y;
        int16_t rw = w->w > 0 ? (int16_t)w->w : parent_r.w;
        int16_t rh = w->h > 0 ? (int16_t)w->h : parent_r.h;
        rt->resolved_rects[i].x = rx;
        rt->resolved_rects[i].y = ry;
        rt->resolved_rects[i].w = rw;
        rt->resolved_rects[i].h = rh;
    }
}

static void mark_widget_dirty(struct fxp_host_runtime *rt, uint16_t widget_id)
{
    if (!rt || !rt->ui_hdr || rt->dirty_full)
        return;
    uint16_t cur = api_current_page();
    resolve_ui_rects(rt, cur);
    for (uint16_t i = 0u; i < rt->ui_hdr->widget_count && i < FXP_HOST_MAX_WIDGETS; ++i) {
        if (rt->ui_widgets[i].widget_id == widget_id && rt->ui_widgets[i].page_id == cur) {
            struct fxp_rect r = rt->resolved_rects[i];
            union_dirty_rect(rt, r.x, r.y, r.w, r.h);
            return;
        }
    }
    mark_dirty_full(rt);
}

static void mark_state_dirty(struct fxp_host_runtime *rt, uint16_t state_id)
{
    if (!rt || !rt->ui_hdr || rt->dirty_full)
        return;
    uint16_t cur = api_current_page();
    resolve_ui_rects(rt, cur);
    int matched = 0;
    for (uint16_t i = 0u; i < rt->ui_hdr->widget_count && i < FXP_HOST_MAX_WIDGETS; ++i) {
        if (rt->ui_widgets[i].page_id == cur && rt->ui_widgets[i].state_id == state_id) {
            struct fxp_rect r = rt->resolved_rects[i];
            union_dirty_rect(rt, r.x, r.y, r.w, r.h);
            matched = 1;
        }
    }
    for (uint16_t i = 0u; i < rt->ui_hdr->softkey_count; ++i) {
        if (rt->ui_softkeys[i].page_id == cur && rt->ui_softkeys[i].state_id == state_id) {
            union_dirty_rect(rt, 0, FXP_SOFTBAR_Y, FXP_SCREEN_W, FXP_SOFTBAR_H);
            matched = 1;
            break;
        }
    }
    if (!matched)
        rt->dirty_ui = 1u;
}

/* ---- SDK vtable implementations: sys ----------------------------------- */

static uint32_t api_now_ms(void) { return g_rt->hal->now_ms(); }
static uint32_t api_now_us(void) { return g_rt->hal->now_us(); }

static int api_get_time_sync(struct fxp_time_sync *out)
{
    if (!g_rt || !out)
        return -1;
    if (g_rt->hal->get_time_sync)
        return g_rt->hal->get_time_sync(out);
    mem_zero(out, sizeof(*out));
    out->mono_us = g_rt->hal->now_us();
    out->utc_us = 1795867200000000ull + (uint64_t)g_rt->hal->now_ms() * 1000ull;
    return 0;
}

static int api_adjust_utc_ms(int32_t delta_ms)
{
    if (!g_rt || !g_rt->hal->adjust_utc_ms)
        return -1;
    int rc = g_rt->hal->adjust_utc_ms(delta_ms);
    g_rt->dirty_topbar = 1u;
    union_dirty_rect(g_rt, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H);
    return rc;
}

static void *api_mem_alloc(size_t bytes, size_t align, uint32_t pool_flags)
{
    if (!g_rt || bytes == 0u)
        return NULL;
    if (align < 8u)
        align = 8u;
    void *ptr = NULL;
    if (pool_flags & FXP_MEM_FAST) {
        ptr = fxp_tlsf_alloc(&g_rt->pool_fast, bytes, align);
        if (!ptr)
            ptr = fxp_tlsf_alloc(&g_rt->pool_vram, bytes, align);
    } else {
        ptr = fxp_tlsf_alloc(&g_rt->pool_vram, bytes, align);
        if (!ptr)
            ptr = fxp_tlsf_alloc(&g_rt->pool_fast, bytes, align);
    }
    if (ptr && (pool_flags & FXP_MEM_ZERO))
        mem_zero(ptr, bytes);
    return ptr;
}

static void *api_mem_realloc(void *ptr, size_t new_bytes)
{
    if (!g_rt)
        return NULL;
    if (!ptr)
        return api_mem_alloc(new_bytes, 8u, FXP_MEM_VRAM);
    if (fxp_tlsf_owns(&g_rt->pool_fast, ptr))
        return fxp_tlsf_realloc(&g_rt->pool_fast, ptr, new_bytes);
    if (fxp_tlsf_owns(&g_rt->pool_vram, ptr))
        return fxp_tlsf_realloc(&g_rt->pool_vram, ptr, new_bytes);
    return NULL;
}

static void api_mem_free(void *ptr)
{
    if (!g_rt || !ptr)
        return;
    if (fxp_tlsf_owns(&g_rt->pool_fast, ptr))
        fxp_tlsf_free(&g_rt->pool_fast, ptr);
    else if (fxp_tlsf_owns(&g_rt->pool_vram, ptr))
        fxp_tlsf_free(&g_rt->pool_vram, ptr);
}

static uint32_t api_mem_mark(uint32_t pool_flags)
{
    if (!g_rt)
        return 0u;
    return fxp_tlsf_mark((pool_flags & FXP_MEM_FAST) ? &g_rt->pool_fast : &g_rt->pool_vram);
}

static int api_mem_rewind(uint32_t pool_flags, uint32_t mark)
{
    if (!g_rt)
        return -1;
    return fxp_tlsf_rewind((pool_flags & FXP_MEM_FAST) ? &g_rt->pool_fast : &g_rt->pool_vram, mark);
}

static size_t api_mem_avail(uint32_t pool_flags)
{
    if (!g_rt)
        return 0u;
    return fxp_tlsf_avail((pool_flags & FXP_MEM_FAST) ? &g_rt->pool_fast : &g_rt->pool_vram);
}

static int api_worker_submit(uint16_t cb_ev_id, void (*fn)(void *arg), void *arg)
{
    if (!g_rt || !g_rt->hal->worker_submit || !fn)
        return -1;
    return g_rt->hal->worker_submit(cb_ev_id, fn, arg);
}

static void api_worker_cancel(void)
{
    if (g_rt && g_rt->hal->worker_cancel)
        g_rt->hal->worker_cancel();
}

static int api_worker_is_busy(void)
{
    return (g_rt && g_rt->hal->worker_is_busy) ? g_rt->hal->worker_is_busy() : 0;
}

static int api_worker_should_stop(void)
{
    return (g_rt && g_rt->hal->worker_should_stop) ? g_rt->hal->worker_should_stop() : 0;
}

static void api_get_perf(struct fxp_perf_stats *out)
{
    if (!g_rt || !out)
        return;
    mem_zero(out, sizeof(*out));
    if (g_rt->hal->get_perf)
        g_rt->hal->get_perf(out);
    out->fast_peak_bytes = (uint32_t)fxp_tlsf_peak(&g_rt->pool_fast);
    out->vram_peak_bytes = (uint32_t)fxp_tlsf_peak(&g_rt->pool_vram);
}

static void api_log_msg(int level, const char *msg)
{
    if (g_rt && g_rt->hal->log_msg)
        g_rt->hal->log_msg(level, msg);
}

static void api_request_exit(void)
{
    if (g_rt)
        g_rt->pending_exit = 1u;
}

/* ---- SDK vtable implementations: radio --------------------------------- */

static void api_radio_get_state(struct fxp_radio_state *out)
{
    if (g_rt && g_rt->hal->get_radio_state && out)
        g_rt->hal->get_radio_state(out);
}

static int api_radio_set_freq(uint8_t vfo, uint64_t hz)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_RIG_CTRL) || !g_rt->hal->set_freq_hz)
        return -1;
    int rc = g_rt->hal->set_freq_hz(vfo, hz);
    g_rt->dirty_topbar = 1u;
    union_dirty_rect(g_rt, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H);
    return rc;
}

static int api_radio_set_mode(uint8_t vfo, uint8_t mode)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_RIG_CTRL) || !g_rt->hal->set_mode)
        return -1;
    int rc = g_rt->hal->set_mode(vfo, mode);
    g_rt->dirty_topbar = 1u;
    union_dirty_rect(g_rt, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H);
    return rc;
}

static int api_radio_set_filter(uint16_t hz)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_RIG_CTRL) || !g_rt->hal->set_filter_hz)
        return -1;
    return g_rt->hal->set_filter_hz(hz);
}

static int api_radio_set_tx_power_dw(uint16_t deciwatts)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_RIG_CTRL) || !g_rt->hal->set_tx_power_dw)
        return -1;
    int rc = g_rt->hal->set_tx_power_dw(deciwatts);
    g_rt->dirty_topbar = 1u;
    union_dirty_rect(g_rt, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H);
    return rc;
}

static int api_radio_set_split_hz(int enabled, uint64_t tx_vfo_hz)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_RIG_CTRL) || !g_rt->hal->set_split_hz)
        return -1;
    int rc = g_rt->hal->set_split_hz(enabled, tx_vfo_hz);
    g_rt->dirty_topbar = 1u;
    union_dirty_rect(g_rt, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H);
    return rc;
}

static int api_radio_cw_key(int down, uint8_t wpm)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_CW_KEY) || !g_rt->hal->cw_key)
        return -1;
    return g_rt->hal->cw_key(down, wpm);
}

static int api_radio_cw_send_text(const char *ascii, uint8_t wpm)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_CW_KEY) || !g_rt->hal->cw_send_text || !ascii)
        return -1;
    return g_rt->hal->cw_send_text(ascii, wpm);
}

static void api_radio_cw_abort(void)
{
    if (g_rt && (g_rt->active_manifest.capabilities & FXP_CAP_CW_KEY) && g_rt->hal->cw_abort)
        g_rt->hal->cw_abort();
}

/* ---- SDK vtable implementations: audio --------------------------------- */

static int api_audio_set_sample_rate(uint32_t hz)
{
    if (!g_rt || !g_rt->hal->set_sample_rate)
        return -1;
    return g_rt->hal->set_sample_rate(hz);
}

static void api_rx_enable(int enabled)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_AUDIO_RX))
        return;
    g_rt->rx_enabled = enabled ? 1u : 0u;
    if (g_rt->hal->rx_enable)
        g_rt->hal->rx_enable(enabled);
}

static void api_audio_get_stream_info(struct fxp_audio_info *out)
{
    if (!g_rt || !out)
        return;
    mem_zero(out, sizeof(*out));
    if (g_rt->hal->get_stream_info)
        g_rt->hal->get_stream_info(out);
}

static int api_tx_available(void)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_AUDIO_TX))
        return 0;
    return g_rt->hal->tx_available ? g_rt->hal->tx_available() : 0;
}

static int api_tx_start(const struct fxp_tx_params *params)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_AUDIO_TX) || !g_rt->hal->tx_start)
        return -1;
    struct fxp_tx_params p;
    if (params)
        p = *params;
    else
        mem_zero(&p, sizeof(p));
    if (p.max_lease_ms == 0u || p.max_lease_ms > 300000u)
        p.max_lease_ms = 180000u;
    int rc = g_rt->hal->tx_start(&p);
    if (rc == 0)
        g_rt->tx_owned = 1u;
    g_rt->dirty_topbar = 1u;
    union_dirty_rect(g_rt, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H);
    return rc;
}

static int api_tx_end(void)
{
    if (!g_rt || !g_rt->hal->tx_end)
        return -1;
    g_rt->tx_owned = 0u;
    g_rt->dirty_topbar = 1u;
    union_dirty_rect(g_rt, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H);
    return g_rt->hal->tx_end();
}

static void api_tx_abort(void)
{
    if (g_rt && g_rt->hal->tx_abort) {
        g_rt->hal->tx_abort();
        g_rt->tx_owned = 0u;
        g_rt->dirty_topbar = 1u;
        union_dirty_rect(g_rt, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H);
    }
}

/* ---- SDK vtable implementations: input --------------------------------- */

static int api_set_dial_mode(uint8_t dial_id, uint8_t route_mode)
{
    if (!g_rt || dial_id >= FXP_DIAL_COUNT || route_mode > FXP_DIAL_ROUTE_PLUGIN)
        return -1;
    if (route_mode == FXP_DIAL_ROUTE_PLUGIN &&
        !(g_rt->active_manifest.capabilities & FXP_CAP_KNOB_CAPTURE))
        return -1;
    g_rt->dial_modes[dial_id] = route_mode;
    return 0;
}

static void api_show_hud(const char *label, const char *value_text, uint16_t duration_ms)
{
    if (!g_rt)
        return;
    fxp_strlcpy(g_rt->hud_label, label ? label : "", sizeof(g_rt->hud_label));
    fxp_strlcpy(g_rt->hud_val, value_text ? value_text : "", sizeof(g_rt->hud_val));
    g_rt->hud_until_ms = g_rt->hal->now_ms() + (duration_ms ? duration_ms : 1500u);
    g_rt->hud_was_active = 1u;
    g_rt->dirty_topbar = 1u;
    union_dirty_rect(g_rt, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H);
}

static void host_beep(struct fxp_host_runtime *rt, uint8_t tone)
{
    if (rt && rt->hal && rt->hal->beep)
        rt->hal->beep(tone ? tone : 1u);
}

static void api_set_key_passthrough(uint16_t key_code, int pass_through)
{
    if (!g_rt || key_code == FXP_KEY_PWR_LOCK || key_code == FXP_KEY_SDX)
        return;
    unsigned idx = key_code - 0x0300u;
    if (idx < 32u) {
        if (pass_through)
            g_rt->key_passthrough_mask |= (1u << idx);
        else
            g_rt->key_passthrough_mask &= ~(1u << idx);
    }
}

static void api_play_beep(uint8_t tone)
{
    host_beep(g_rt, tone);
}

/* ---- SDK vtable implementations: ui ------------------------------------ */

static int api_push_page(uint16_t page_id)
{
    if (!g_rt || !find_page(g_rt, page_id) || g_rt->page_depth >= 8u)
        return -1;
    const struct fxp_ui_page_def *p = find_page(g_rt, page_id);
    g_rt->page_stack[g_rt->page_depth++] = page_id;
    g_rt->focused_widget_id = p ? p->default_focus_id : 0u;
    g_rt->focus_locked = 0u;
    mark_dirty_full(g_rt);
    return 0;
}

static int api_pop_page(void)
{
    if (!g_rt || g_rt->page_depth <= 1u)
        return -1;
    --g_rt->page_depth;
    const struct fxp_ui_page_def *p = find_page(g_rt, g_rt->page_stack[g_rt->page_depth - 1u]);
    g_rt->focused_widget_id = p ? p->default_focus_id : 0u;
    g_rt->focus_locked = 0u;
    mark_dirty_full(g_rt);
    return 0;
}

static void api_set_int(uint16_t state_id, int32_t value)
{
    if (!g_rt || state_id >= FXP_HOST_MAX_STATES)
        return;
    if (g_rt->int_states[state_id] != value) {
        g_rt->int_states[state_id] = value;
        mark_state_dirty(g_rt, state_id);
    }
}

static void api_set_str(uint16_t state_id, const char *str)
{
    if (!g_rt || state_id >= FXP_HOST_MAX_STATES)
        return;
    fxp_strlcpy(g_rt->str_states[state_id], str ? str : "", FXP_HOST_STR_CAP);
    mark_state_dirty(g_rt, state_id);
}

static int32_t api_get_int(uint16_t state_id)
{
    return (g_rt && state_id < FXP_HOST_MAX_STATES) ? g_rt->int_states[state_id] : 0;
}

static const char *api_get_str(uint16_t state_id)
{
    return (g_rt && state_id < FXP_HOST_MAX_STATES) ? g_rt->str_states[state_id] : "";
}

static int api_set_softkey(uint16_t page_id, uint8_t slot, const char *label, uint8_t style)
{
    if (!g_rt || slot > 5u)
        return -1;
    struct fxp_softkey_override *free_ov = NULL;
    for (unsigned i = 0u; i < 16u; ++i) {
        if (g_rt->softkey_ov[i].active &&
            g_rt->softkey_ov[i].page_id == page_id &&
            g_rt->softkey_ov[i].slot == slot) {
            free_ov = &g_rt->softkey_ov[i];
            break;
        }
        if (!free_ov && !g_rt->softkey_ov[i].active)
            free_ov = &g_rt->softkey_ov[i];
    }
    if (!free_ov)
        free_ov = &g_rt->softkey_ov[0];
    free_ov->active = 1u;
    free_ov->page_id = page_id;
    free_ov->slot = slot;
    free_ov->style = style;
    fxp_strlcpy(free_ov->label, label ? label : "", sizeof(free_ov->label));
    if (page_id == api_current_page())
        union_dirty_rect(g_rt, 0, FXP_SOFTBAR_Y, FXP_SCREEN_W, FXP_SOFTBAR_H);
    return 0;
}

static int api_set_topbar_badge(const char *text, uint16_t fg_565, uint16_t bg_565)
{
    if (!g_rt)
        return -1;
    fxp_strlcpy(g_rt->badge_text, text ? text : "", sizeof(g_rt->badge_text));
    g_rt->badge_fg = fg_565;
    g_rt->badge_bg = bg_565;
    g_rt->dirty_topbar = 1u;
    union_dirty_rect(g_rt, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H);
    return 0;
}

static struct fxp_list_store *find_or_alloc_list(struct fxp_host_runtime *rt, uint16_t widget_id)
{
    struct fxp_list_store *free_slot = NULL;
    for (unsigned i = 0u; i < FXP_HOST_MAX_LISTS; ++i) {
        if (rt->lists[i].widget_id == widget_id)
            return &rt->lists[i];
        if (!free_slot && rt->lists[i].widget_id == 0u)
            free_slot = &rt->lists[i];
    }
    if (free_slot) {
        free_slot->widget_id = widget_id;
        free_slot->count = 0u;
        free_slot->scroll = 0u;
        free_slot->selected = -1;
    }
    return free_slot;
}

static void api_list_clear(uint16_t widget_id)
{
    if (!g_rt)
        return;
    struct fxp_list_store *l = find_or_alloc_list(g_rt, widget_id);
    if (l) {
        l->count = 0u;
        l->scroll = 0u;
        l->selected = -1;
        mark_widget_dirty(g_rt, widget_id);
    }
}

static int api_list_append(uint16_t widget_id, const char *cols_tsv, uint16_t tag_565, uint16_t fg_565)
{
    if (!g_rt || !cols_tsv)
        return -1;
    struct fxp_list_store *l = find_or_alloc_list(g_rt, widget_id);
    if (!l)
        return -1;
    if (l->count >= FXP_HOST_LIST_ROWS) {
        for (unsigned i = 1u; i < FXP_HOST_LIST_ROWS; ++i)
            l->rows[i - 1u] = l->rows[i];
        l->count = FXP_HOST_LIST_ROWS - 1u;
        if (l->selected > 0)
            l->selected--;
    }
    unsigned row = l->count++;
    fxp_strlcpy(l->rows[row].text, cols_tsv, FXP_HOST_LIST_CAP);
    l->rows[row].tag_565 = tag_565;
    l->rows[row].fg_rgb565 = fg_565 ? fg_565 : FXP_COL_TEXT;
    mark_widget_dirty(g_rt, widget_id);
    return (int)row;
}

static int api_list_set_row(uint16_t widget_id, unsigned row, const char *cols_tsv, uint16_t tag_565, uint16_t fg_565)
{
    if (!g_rt || !cols_tsv)
        return -1;
    struct fxp_list_store *l = find_or_alloc_list(g_rt, widget_id);
    if (!l || row >= FXP_HOST_LIST_ROWS)
        return -1;
    if (row >= l->count)
        l->count = (uint16_t)(row + 1u);
    fxp_strlcpy(l->rows[row].text, cols_tsv, FXP_HOST_LIST_CAP);
    l->rows[row].tag_565 = tag_565;
    l->rows[row].fg_rgb565 = fg_565 ? fg_565 : FXP_COL_TEXT;
    mark_widget_dirty(g_rt, widget_id);
    return 0;
}

static int api_list_set_view(uint16_t widget_id, int16_t scroll, int16_t selected)
{
    if (!g_rt)
        return -1;
    struct fxp_list_store *l = find_or_alloc_list(g_rt, widget_id);
    if (!l)
        return -1;
    if (scroll >= 0)
        l->scroll = (uint16_t)scroll;
    if (selected >= -1 && selected < (int16_t)l->count)
        l->selected = selected;
    mark_widget_dirty(g_rt, widget_id);
    return 0;
}

static int api_list_count(uint16_t widget_id)
{
    if (!g_rt)
        return 0;
    for (unsigned i = 0u; i < FXP_HOST_MAX_LISTS; ++i) {
        if (g_rt->lists[i].widget_id == widget_id)
            return g_rt->lists[i].count;
    }
    return 0;
}

static int api_canvas_config(uint16_t widget_id, void *pixels, uint16_t w, uint16_t h,
                             uint8_t fmt, uint32_t gfx_flags)
{
    if (!g_rt)
        return -1;
    if (!(gfx_flags & FXP_CANVAS_DIRECT_DRAW) && pixels && (w == 0u || h == 0u))
        return -1;
    for (unsigned i = 0u; i < FXP_HOST_MAX_CANVASES; ++i) {
        if (g_rt->canvases[i].widget_id == widget_id || g_rt->canvases[i].widget_id == 0u) {
            g_rt->canvases[i].widget_id = widget_id;
            g_rt->canvases[i].pixels = pixels;
            g_rt->canvases[i].w = w;
            g_rt->canvases[i].h = h;
            g_rt->canvases[i].format = fmt;
            g_rt->canvases[i].gfx_flags = gfx_flags;
            g_rt->canvases[i].dirty = 1u;
            mark_widget_dirty(g_rt, widget_id);
            return 0;
        }
    }
    return -1;
}

static void api_invalidate_rect(uint16_t widget_id, int16_t x, int16_t y, int16_t w, int16_t h)
{
    if (!g_rt)
        return;
    for (unsigned i = 0u; i < FXP_HOST_MAX_CANVASES; ++i) {
        if (g_rt->canvases[i].widget_id == widget_id) {
            g_rt->canvases[i].dirty = 1u;
            break;
        }
    }
    if (w <= 0 || h <= 0 || !g_rt->ui_hdr) {
        mark_widget_dirty(g_rt, widget_id);
        return;
    }
    uint16_t cur = api_current_page();
    resolve_ui_rects(g_rt, cur);
    for (uint16_t i = 0u; i < g_rt->ui_hdr->widget_count && i < FXP_HOST_MAX_WIDGETS; ++i) {
        if (g_rt->ui_widgets[i].widget_id == widget_id && g_rt->ui_widgets[i].page_id == cur) {
            struct fxp_rect wr = g_rt->resolved_rects[i];
            int sx = wr.x + x;
            int sy = wr.y + y;
            int sw = w;
            int sh = h;
            if (sx < wr.x) { sw -= (wr.x - sx); sx = wr.x; }
            if (sy < wr.y) { sh -= (wr.y - sy); sy = wr.y; }
            if (sx + sw > wr.x + wr.w) sw = (wr.x + wr.w) - sx;
            if (sy + sh > wr.y + wr.h) sh = (wr.y + wr.h) - sy;
            union_dirty_rect(g_rt, sx, sy, sw, sh);
            return;
        }
    }
    mark_dirty_full(g_rt);
}

static void api_open_keyboard(uint16_t cb_ev_id, const char *title, const char *init_txt,
                              uint8_t max_len, uint32_t kb_flags, const char *macro_row)
{
    if (!g_rt)
        return;
    g_rt->modal_type = FXP_MODAL_KEYBOARD;
    g_rt->modal_cb_event = cb_ev_id;
    fxp_strlcpy(g_rt->modal_title, title ? title : "TEXT INPUT", sizeof(g_rt->modal_title));
    fxp_strlcpy(g_rt->kb_buf, init_txt ? init_txt : "", sizeof(g_rt->kb_buf));
    g_rt->kb_len = (uint8_t)fxp_strnlen(g_rt->kb_buf, sizeof(g_rt->kb_buf));
    g_rt->kb_max_len = (max_len > 0u && max_len < FXP_HOST_STR_CAP) ? max_len : (FXP_HOST_STR_CAP - 1u);
    g_rt->kb_flags = kb_flags;
    g_rt->kb_shift = 1u;
    fxp_strlcpy(g_rt->kb_macro_row, macro_row ? macro_row : "", sizeof(g_rt->kb_macro_row));
    mark_dirty_full(g_rt);
}

typedef struct {
    struct fxp_host_runtime *rt;
    const char *ext;
} picker_scan_ctx;

static int picker_cb(const struct fxp_dir_entry *ent, void *user)
{
    picker_scan_ctx *ctx = (picker_scan_ctx *)user;
    if (!ent || ent->is_dir || ctx->rt->picker_count >= FXP_HOST_PICKER_FILES)
        return 0;
    if (!ends_with_ci(ent->name, ctx->ext))
        return 0;
    unsigned idx = ctx->rt->picker_count++;
    fxp_strlcpy(ctx->rt->picker_names[idx], ent->name, FXP_HOST_PICKER_NAME);
    ctx->rt->picker_sizes[idx] = ent->size;
    return 0;
}

static void build_sandbox_path(const struct fxp_host_runtime *rt, const char *rel, char *out, size_t cap)
{
    const char *prefix = "I:\\FTX-1\\PLUGINS\\DATA\\";
    const char *root_prefix = "I:\\FTX-1\\";
    size_t p = 0u;
    if (rel && rel[0] == '@' && rel[1] == 'r' && rel[2] == 'o' &&
        rel[3] == 'o' && rel[4] == 't' && (rel[5] == '/' || rel[5] == '\\')) {
        for (size_t i = 0u; root_prefix[i] && p + 2u < cap; ++i)
            out[p++] = root_prefix[i];
        rel += 6;
    } else {
        for (size_t i = 0u; prefix[i] && p + 2u < cap; ++i)
            out[p++] = prefix[i];
        for (size_t i = 0u; rt->active_manifest.plugin_id[i] && p + 2u < cap; ++i)
            out[p++] = rt->active_manifest.plugin_id[i];
        if (p + 2u < cap)
            out[p++] = '\\';
    }
    if (rel) {
        for (size_t i = 0u; rel[i] && p + 1u < cap; ++i) {
            if (rel[i] == '.' && rel[i + 1u] == '.')
                continue;
            out[p++] = (rel[i] == '/') ? '\\' : rel[i];
        }
    }
    out[p] = '\0';
}

static void notify_picker_highlight(struct fxp_host_runtime *rt)
{
    if (rt->picker_on_highlight && rt->picker_selected < rt->picker_count)
        rt->picker_on_highlight(rt->picker_names[rt->picker_selected], rt->picker_user);
}

static void api_open_file_picker(uint16_t cb_ev_id, const char *sub_dir, const char *ext_filter,
                                 void (*on_highlight)(const char *name, void *user), void *user)
{
    if (!g_rt)
        return;
    g_rt->modal_type = FXP_MODAL_PICKER;
    g_rt->modal_cb_event = cb_ev_id;
    fxp_strlcpy(g_rt->modal_title, "SELECT FILE", sizeof(g_rt->modal_title));
    fxp_strlcpy(g_rt->picker_ext, ext_filter ? ext_filter : "", sizeof(g_rt->picker_ext));
    build_sandbox_path(g_rt, sub_dir ? sub_dir : "", g_rt->picker_dir, sizeof(g_rt->picker_dir));
    g_rt->picker_count = 0u;
    g_rt->picker_selected = 0u;
    g_rt->picker_page = 0u;
    g_rt->picker_on_highlight = on_highlight;
    g_rt->picker_user = user;
    if (g_rt->hal->dir_mkdir)
        g_rt->hal->dir_mkdir(g_rt->picker_dir);
    if (g_rt->hal->dir_list) {
        picker_scan_ctx ctx = { g_rt, g_rt->picker_ext };
        g_rt->hal->dir_list(g_rt->picker_dir, picker_cb, &ctx);
    }
    notify_picker_highlight(g_rt);
    mark_dirty_full(g_rt);
}

static void api_open_confirm(uint16_t cb_ev, const char *title, const char *body)
{
    if (!g_rt)
        return;
    g_rt->modal_type = FXP_MODAL_CONFIRM;
    g_rt->modal_cb_event = cb_ev;
    fxp_strlcpy(g_rt->modal_title, title ? title : "CONFIRM", sizeof(g_rt->modal_title));
    fxp_strlcpy(g_rt->confirm_body, body ? body : "", sizeof(g_rt->confirm_body));
    mark_dirty_full(g_rt);
}

static void api_toast(const char *msg, uint16_t duration_ms)
{
    if (!g_rt)
        return;
    fxp_strlcpy(g_rt->toast_msg, msg ? msg : "", sizeof(g_rt->toast_msg));
    g_rt->toast_until_ms = g_rt->hal->now_ms() + (duration_ms ? duration_ms : 1800u);
    g_rt->toast_was_active = 1u;
    mark_dirty_full(g_rt);
}

/* ---- SDK vtable implementations: storage ------------------------------- */

struct fxp_cfg_envelope {
    uint32_t magic;
    uint16_t schema_ver;
    uint16_t size;
    uint32_t crc32;
};

static int api_config_load(void *cfg, size_t size, uint16_t schema_ver)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_SD_STORAGE) || !cfg || size > 4096u)
        return -1;
    char path[128];
    build_sandbox_path(g_rt, "config.bin", path, sizeof(path));
    void *f = g_rt->hal->file_open(path, "rb");
    if (!f)
        return -1;
    struct fxp_cfg_envelope env;
    size_t hr = g_rt->hal->file_read(&env, sizeof(env), f);
    int ok = 0;
    if (hr == sizeof(env) && env.magic == 0x46434647u &&
        env.schema_ver == schema_ver && env.size == size) {
        size_t dr = g_rt->hal->file_read(cfg, size, f);
        if (dr == size && fxp_crc32(cfg, size) == env.crc32)
            ok = 1;
    }
    g_rt->hal->file_close(f);
    return ok ? 0 : -1;
}

static int api_config_save(const void *cfg, size_t size, uint16_t schema_ver)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_SD_STORAGE) || !cfg || size > 4096u)
        return -1;
    char dir_path[128], file_path[128];
    build_sandbox_path(g_rt, "", dir_path, sizeof(dir_path));
    if (g_rt->hal->dir_mkdir)
        g_rt->hal->dir_mkdir(dir_path);
    build_sandbox_path(g_rt, "config.bin", file_path, sizeof(file_path));
    void *f = g_rt->hal->file_open(file_path, "wb");
    if (!f)
        return -1;
    struct fxp_cfg_envelope env = {
        0x46434647u, schema_ver, (uint16_t)size, fxp_crc32(cfg, size)
    };
    size_t w1 = g_rt->hal->file_write(&env, sizeof(env), f);
    size_t w2 = g_rt->hal->file_write(cfg, size, f);
    int rc = g_rt->hal->file_close(f);
    return (w1 == sizeof(env) && w2 == size && rc == 0) ? 0 : -1;
}

static fxp_file_t *api_fopen(const char *rel_path, const char *mode)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_SD_STORAGE))
        return NULL;
    char dir_path[128], full_path[128];
    build_sandbox_path(g_rt, "", dir_path, sizeof(dir_path));
    if (mode && (mode[0] == 'w' || mode[0] == 'a') && g_rt->hal->dir_mkdir)
        g_rt->hal->dir_mkdir(dir_path);
    build_sandbox_path(g_rt, rel_path, full_path, sizeof(full_path));
    return g_rt->hal->file_open(full_path, mode);
}

static size_t api_fread(void *ptr, size_t bytes, fxp_file_t *f) { return g_rt->hal->file_read(ptr, bytes, f); }
static size_t api_fwrite(const void *ptr, size_t bytes, fxp_file_t *f) { return g_rt->hal->file_write(ptr, bytes, f); }
static int api_fclose(fxp_file_t *f) { return g_rt->hal->file_close(f); }

static int api_fremove(const char *rel_path)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_SD_STORAGE) || !g_rt->hal->file_remove)
        return -1;
    char full_path[128];
    build_sandbox_path(g_rt, rel_path, full_path, sizeof(full_path));
    return g_rt->hal->file_remove(full_path);
}

static int api_frename(const char *old_rel, const char *new_rel)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_SD_STORAGE) || !g_rt->hal->file_rename)
        return -1;
    char old_full[128], new_full[128];
    build_sandbox_path(g_rt, old_rel, old_full, sizeof(old_full));
    build_sandbox_path(g_rt, new_rel, new_full, sizeof(new_full));
    return g_rt->hal->file_rename(old_full, new_full);
}

static int api_mkdir(const char *rel_dir)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_SD_STORAGE) || !g_rt->hal->dir_mkdir)
        return -1;
    char full_dir[128];
    build_sandbox_path(g_rt, rel_dir, full_dir, sizeof(full_dir));
    return g_rt->hal->dir_mkdir(full_dir);
}

static int api_stat(const char *rel_path, struct fxp_file_stat *out)
{
    if (!g_rt || !out || !(g_rt->active_manifest.capabilities & FXP_CAP_SD_STORAGE) || !g_rt->hal->file_stat)
        return -1;
    char full_path[128];
    build_sandbox_path(g_rt, rel_path, full_path, sizeof(full_path));
    return g_rt->hal->file_stat(full_path, out);
}

typedef struct {
    const char *ext;
    fxp_dir_cb  cb;
    void       *user;
} api_dir_ctx;

static int api_dir_wrap_cb(const struct fxp_dir_entry *ent, void *user)
{
    api_dir_ctx *ctx = (api_dir_ctx *)user;
    if (!ent || !ctx->cb)
        return 1;
    if (ctx->ext && ctx->ext[0] && !ent->is_dir && !ends_with_ci(ent->name, ctx->ext))
        return 0;
    return ctx->cb(ent, ctx->user);
}

static int api_dir_list(const char *rel_dir, const char *ext_filter, fxp_dir_cb cb, void *user)
{
    if (!g_rt || !cb || !(g_rt->active_manifest.capabilities & FXP_CAP_SD_STORAGE) || !g_rt->hal->dir_list)
        return -1;
    char full_dir[128];
    build_sandbox_path(g_rt, rel_dir ? rel_dir : "", full_dir, sizeof(full_dir));
    api_dir_ctx ctx = { ext_filter, cb, user };
    return g_rt->hal->dir_list(full_dir, api_dir_wrap_cb, &ctx);
}

static int api_write_file_async(uint16_t cb_ev_id, const char *rel_path, const char *tmp_rel,
                                const void *data, size_t bytes)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_SD_STORAGE) || !data || bytes == 0u)
        return -1;
    char dir_path[128], full_path[128], tmp_full[128];
    build_sandbox_path(g_rt, "", dir_path, sizeof(dir_path));
    if (g_rt->hal->dir_mkdir)
        g_rt->hal->dir_mkdir(dir_path);
    build_sandbox_path(g_rt, rel_path, full_path, sizeof(full_path));
    if (tmp_rel && tmp_rel[0]) {
        build_sandbox_path(g_rt, tmp_rel, tmp_full, sizeof(tmp_full));
    } else {
        fxp_strlcpy(tmp_full, full_path, sizeof(tmp_full));
        size_t l = fxp_strnlen(tmp_full, sizeof(tmp_full));
        fxp_strlcpy(tmp_full + l, ".TMP", sizeof(tmp_full) - l);
    }
    if (g_rt->hal->write_file_async)
        return g_rt->hal->write_file_async(cb_ev_id, full_path, tmp_full, data, bytes);
    /* Synchronous fallback if HAL does not implement async worker */
    void *f = g_rt->hal->file_open(tmp_full, "wb");
    if (!f)
        return -1;
    size_t wr = g_rt->hal->file_write(data, bytes, f);
    int rc = g_rt->hal->file_close(f);
    if (wr != bytes || rc != 0)
        return -1;
    if (g_rt->hal->file_rename) {
        if (g_rt->hal->file_remove)
            g_rt->hal->file_remove(full_path);
        rc = g_rt->hal->file_rename(tmp_full, full_path);
    }
    fxp_host_post_event(g_rt, g_rt->session_gen, FXP_EV_IO_DONE, cb_ev_id, rc == 0 ? 0 : -1, NULL);
    return rc;
}

static int api_qso_append(const struct fxp_qso_record *qso)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_SD_STORAGE) || !g_rt->hal->qso_log_append)
        return -1;
    return g_rt->hal->qso_log_append(qso);
}

static int api_qso_worked(const char *callsign, uint64_t freq_hz, const char *mode_str)
{
    if (!g_rt || !g_rt->hal->qso_is_worked)
        return 0;
    return g_rt->hal->qso_is_worked(callsign, freq_hz, mode_str);
}

static int api_qso_recent_get(uint32_t index, struct fxp_qso_record *out)
{
    if (!g_rt || !out || !g_rt->hal->qso_recent_get)
        return -1;
    return g_rt->hal->qso_recent_get(index, out);
}

/* ---- SDK vtable implementations: swr ----------------------------------- */

static int api_swr_open(uint8_t span_idx)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_SWR_SWEEP) || !g_rt->hal->swr_open)
        return -1;
    int rc = g_rt->hal->swr_open(span_idx);
    if (rc == 0)
        g_rt->swr_owned = 1u;
    mark_dirty_full(g_rt);
    return rc;
}

static int api_swr_start(uint8_t span_idx)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_SWR_SWEEP) || !g_rt->hal->swr_start)
        return -1;
    int rc = g_rt->hal->swr_start(span_idx);
    if (rc == 0)
        g_rt->swr_owned = 1u;
    mark_dirty_full(g_rt);
    return rc;
}

static int api_swr_stop(void)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_SWR_SWEEP) || !g_rt->hal->swr_stop)
        return -1;
    return g_rt->hal->swr_stop();
}

static int api_swr_close(void)
{
    if (!g_rt || !(g_rt->active_manifest.capabilities & FXP_CAP_SWR_SWEEP) || !g_rt->hal->swr_close)
        return -1;
    g_rt->swr_owned = 0u;
    return g_rt->hal->swr_close();
}

static int api_swr_poll(struct fxp_swr_status *out)
{
    if (!g_rt || !out || !(g_rt->active_manifest.capabilities & FXP_CAP_SWR_SWEEP) || !g_rt->hal->swr_poll)
        return -1;
    return g_rt->hal->swr_poll(out);
}

static void init_host_api(void)
{
    if (g_host_api.abi_version == FXP_ABI_VERSION)
        return;
    g_host_api.abi_version = FXP_ABI_VERSION;
    g_host_api.struct_size = sizeof(struct fxp_host_api);

    g_host_api.sys.now_ms             = api_now_ms;
    g_host_api.sys.now_us             = api_now_us;
    g_host_api.sys.get_time_sync      = api_get_time_sync;
    g_host_api.sys.adjust_utc_ms      = api_adjust_utc_ms;
    g_host_api.sys.mem_alloc          = api_mem_alloc;
    g_host_api.sys.mem_realloc        = api_mem_realloc;
    g_host_api.sys.mem_free           = api_mem_free;
    g_host_api.sys.mem_mark           = api_mem_mark;
    g_host_api.sys.mem_rewind         = api_mem_rewind;
    g_host_api.sys.mem_avail          = api_mem_avail;
    g_host_api.sys.worker_submit      = api_worker_submit;
    g_host_api.sys.worker_cancel      = api_worker_cancel;
    g_host_api.sys.worker_is_busy     = api_worker_is_busy;
    g_host_api.sys.worker_should_stop = api_worker_should_stop;
    g_host_api.sys.get_perf           = api_get_perf;
    g_host_api.sys.log_msg            = api_log_msg;
    g_host_api.sys.request_exit       = api_request_exit;

    fxp_dsp_bind_table(&g_host_api);
    fxp_gfx_bind_table(&g_host_api);

    g_host_api.radio.get_state       = api_radio_get_state;
    g_host_api.radio.set_freq_hz     = api_radio_set_freq;
    g_host_api.radio.set_mode        = api_radio_set_mode;
    g_host_api.radio.set_filter_hz   = api_radio_set_filter;
    g_host_api.radio.set_tx_power_dw = api_radio_set_tx_power_dw;
    g_host_api.radio.set_split_hz    = api_radio_set_split_hz;
    g_host_api.radio.cw_key          = api_radio_cw_key;
    g_host_api.radio.cw_send_text    = api_radio_cw_send_text;
    g_host_api.radio.cw_abort        = api_radio_cw_abort;

    g_host_api.audio.set_sample_rate = api_audio_set_sample_rate;
    g_host_api.audio.rx_enable       = api_rx_enable;
    g_host_api.audio.get_stream_info = api_audio_get_stream_info;
    g_host_api.audio.tx_available    = api_tx_available;
    g_host_api.audio.tx_start        = api_tx_start;
    g_host_api.audio.tx_end          = api_tx_end;
    g_host_api.audio.tx_abort        = api_tx_abort;

    g_host_api.input.set_dial_mode        = api_set_dial_mode;
    g_host_api.input.show_hud             = api_show_hud;
    g_host_api.input.set_key_pass_through = api_set_key_passthrough;
    g_host_api.input.play_beep            = api_play_beep;

    g_host_api.ui.push_page        = api_push_page;
    g_host_api.ui.pop_page         = api_pop_page;
    g_host_api.ui.current_page     = api_current_page;
    g_host_api.ui.set_int          = api_set_int;
    g_host_api.ui.set_str          = api_set_str;
    g_host_api.ui.get_int          = api_get_int;
    g_host_api.ui.get_str          = api_get_str;
    g_host_api.ui.set_softkey      = api_set_softkey;
    g_host_api.ui.set_topbar_badge = api_set_topbar_badge;
    g_host_api.ui.list_clear       = api_list_clear;
    g_host_api.ui.list_append      = api_list_append;
    g_host_api.ui.list_set_row     = api_list_set_row;
    g_host_api.ui.list_set_view    = api_list_set_view;
    g_host_api.ui.list_count       = api_list_count;
    g_host_api.ui.canvas_config    = api_canvas_config;
    g_host_api.ui.invalidate_rect  = api_invalidate_rect;
    g_host_api.ui.open_keyboard    = api_open_keyboard;
    g_host_api.ui.open_file_picker = api_open_file_picker;
    g_host_api.ui.open_confirm     = api_open_confirm;
    g_host_api.ui.toast            = api_toast;

    g_host_api.storage.config_load      = api_config_load;
    g_host_api.storage.config_save      = api_config_save;
    g_host_api.storage.fopen            = api_fopen;
    g_host_api.storage.fread            = api_fread;
    g_host_api.storage.fwrite           = api_fwrite;
    g_host_api.storage.fclose           = api_fclose;
    g_host_api.storage.remove           = api_fremove;
    g_host_api.storage.rename           = api_frename;
    g_host_api.storage.mkdir            = api_mkdir;
    g_host_api.storage.stat             = api_stat;
    g_host_api.storage.dir_list         = api_dir_list;
    g_host_api.storage.write_file_async = api_write_file_async;
    g_host_api.storage.qso_log_append   = api_qso_append;
    g_host_api.storage.qso_is_worked    = api_qso_worked;
    g_host_api.storage.qso_recent_get   = api_qso_recent_get;

    g_host_api.swr.open  = api_swr_open;
    g_host_api.swr.start = api_swr_start;
    g_host_api.swr.stop  = api_swr_stop;
    g_host_api.swr.close = api_swr_close;
    g_host_api.swr.poll  = api_swr_poll;
}

const struct fxp_host_api *fxp_host_get_api(struct fxp_host_runtime *rt)
{
    init_host_api();
    g_rt = rt;
    return &g_host_api;
}

/* ---- Plugin Scan / Load / Unload Lifecycle ----------------------------- */

void fxp_host_init(struct fxp_host_runtime *rt, const struct fxp_hal *hal,
                   void *arena_base, size_t arena_bytes)
{
    init_host_api();
    mem_zero(rt, sizeof(*rt));
    rt->hal = hal;
    rt->arena_base = (uint8_t *)arena_base;
    rt->arena_bytes = arena_bytes;
    if (rt->arena_base && arena_bytes > FXP_HOST_RSVD_BYTES + FXP_FAST_POOL_BYTES + FXP_PLUGIN_MIN_SLOT) {
        rt->ui_store_base = rt->arena_base + 4096u;
        rt->ui_store_cap  = FXP_HOST_RSVD_BYTES - 4096u;
        rt->cfg_fast_base = rt->arena_base + FXP_HOST_RSVD_BYTES;
        rt->cfg_fast_cap  = FXP_FAST_POOL_BYTES;
        rt->cfg_vram_base = rt->arena_base + FXP_HOST_RSVD_BYTES + FXP_FAST_POOL_BYTES + FXP_PLUGIN_MAX_IMAGE;
        if (arena_bytes > FXP_HOST_RSVD_BYTES + FXP_FAST_POOL_BYTES + FXP_PLUGIN_MAX_IMAGE)
            rt->cfg_vram_cap = arena_bytes - (FXP_HOST_RSVD_BYTES + FXP_FAST_POOL_BYTES + FXP_PLUGIN_MAX_IMAGE);
    }
    g_rt = rt;
    reset_pools(rt);
    rt->session_gen = 1u;
    rt->screen_state = FXP_SCREEN_INACTIVE;
    mark_dirty_full(rt);
}

void fxp_host_configure_memory(struct fxp_host_runtime *rt,
                               void *ui_base, size_t ui_cap,
                               void *fast_base, size_t fast_cap,
                               void *vram_base, size_t vram_cap)
{
    if (!rt)
        return;
    rt->ui_store_base = (uint8_t *)ui_base;
    rt->ui_store_cap  = ui_cap;
    rt->cfg_fast_base = (uint8_t *)fast_base;
    rt->cfg_fast_cap  = fast_cap;
    rt->cfg_vram_base = (uint8_t *)vram_base;
    rt->cfg_vram_cap  = vram_cap;
    reset_pools(rt);
}

void fxp_host_set_extra_vram(struct fxp_host_runtime *rt, void *extra_base, size_t extra_cap)
{
    if (!rt)
        return;
    rt->cfg_extra_vram_base = (uint8_t *)extra_base;
    rt->cfg_extra_vram_cap  = extra_cap;
    reset_pools(rt);
}

int fxp_host_add_vram_region(struct fxp_host_runtime *rt, void *base, size_t bytes)
{
    if (!rt)
        return -1;
    return fxp_tlsf_add_region(&rt->pool_vram, base, bytes);
}

static int validate_manifest_hdr(const struct fxp_manifest *m)
{
    if (m->magic != FXP_MAGIC || m->format_version != FXP_FORMAT_VERSION)
        return 0;
    if (m->target_abi != FXP_ABI_VERSION)
        return 0;
    if (fxp_crc32(m, offsetof(struct fxp_manifest, header_crc32)) != m->header_crc32)
        return 0;
    if (m->ui_offset < sizeof(*m) || m->ui_size < sizeof(struct fxp_ui_bin_header) ||
        m->code_offset < m->ui_offset + m->ui_size)
        return 0;
    if (m->code_size + m->bss_size > FXP_PLUGIN_MAX_IMAGE)
        return 0;
    return 1;
}

static int launcher_scan_cb(const struct fxp_dir_entry *ent, void *user)
{
    struct fxp_launcher_scan_buf *scan = (struct fxp_launcher_scan_buf *)user;
    if (!ent || ent->is_dir || scan->count >= FXP_HOST_MAX_APPS)
        return 0;
    if (ent->size != 0u && ent->size < sizeof(struct fxp_manifest))
        return 0;
    if (!ends_with_ci(ent->name, ".FXP"))
        return 0;

    unsigned idx = scan->count++;
    fxp_strlcpy(scan->names[idx], ent->name, FXP_HOST_PICKER_NAME);
    scan->sizes[idx] = ent->size;
    return 0;
}

void fxp_host_scan_plugins(struct fxp_host_runtime *rt)
{
    rt->app_count = 0u;
    rt->app_selected = 0u;
    rt->launcher_page = 0u;
    if (!rt->hal->dir_list || !rt->hal->file_open) {
        mark_dirty_full(rt);
        return;
    }

    struct fxp_launcher_scan_buf *scan = &rt->scan_tmp;
    mem_zero(scan, sizeof(*scan));
    rt->hal->dir_list("I:\\FTX-1\\PLUGINS", launcher_scan_cb, scan);

    for (unsigned i = 0u; i < scan->count && rt->app_count < FXP_HOST_MAX_APPS; ++i) {
        char full[96] = "I:\\FTX-1\\PLUGINS\\";
        size_t p = fxp_strnlen(full, sizeof(full));
        fxp_strlcpy(full + p, scan->names[i], sizeof(full) - p);

        void *f = rt->hal->file_open(full, "rb");
        if (!f)
            continue;
        struct fxp_manifest *m = &rt->manifest_tmp;
        size_t rd = rt->hal->file_read(m, sizeof(*m), f);
        rt->hal->file_close(f);
        if (rd != sizeof(*m) || !validate_manifest_hdr(m))
            continue;

        uint32_t ui_end = m->ui_offset + m->ui_size;
        uint32_t code_end = m->code_offset + m->code_size;
        uint32_t min_bytes = (ui_end > code_end) ? ui_end : code_end;
        uint32_t size = scan->sizes[i];
        if (size == 0u) {
            if (min_bytes < sizeof(struct fxp_manifest))
                continue;
            size = min_bytes;
        }

        struct fxp_app_slot *slot = &rt->apps[rt->app_count++];
        slot->manifest = *m;
        fxp_strlcpy(slot->path, full, sizeof(slot->path));
        slot->file_bytes = size;
        slot->valid = 1u;
    }
    mark_dirty_full(rt);
}

void fxp_host_enter_launcher(struct fxp_host_runtime *rt)
{
    g_rt = rt;
    rt->screen_state = FXP_SCREEN_LAUNCHER;
    rt->modal_type = FXP_MODAL_NONE;
    rt->last_error[0] = '\0';
    fxp_host_scan_plugins(rt);
    if (rt->hal->get_radio_state)
        rt->hal->get_radio_state(&rt->last_radio);
    mark_dirty_full(rt);
}

static void dispatch_event(struct fxp_host_runtime *rt, uint16_t type, uint16_t id,
                           int32_t param, const char *text)
{
    if (rt->active_entry && rt->active_entry->on_event) {
        struct fxp_event ev = { type, id, param, text };
        rt->active_entry->on_event(&ev);
    }
}

void fxp_host_post_event(struct fxp_host_runtime *rt, uint32_t session_gen,
                         uint16_t type, uint16_t id, int32_t param, const char *text)
{
    if (!rt || rt->screen_state != FXP_SCREEN_RUNNING || !rt->active_entry)
        return;
    if (session_gen != 0u && session_gen != rt->session_gen)
        return;
    g_rt = rt;
    dispatch_event(rt, type, id, param, text);
    if (rt->pending_exit)
        fxp_host_stop_active(rt);
}

int fxp_host_launch_slot(struct fxp_host_runtime *rt, unsigned slot_index)
{
    if (slot_index >= rt->app_count || !rt->apps[slot_index].valid)
        return -1;
    const struct fxp_app_slot *slot = &rt->apps[slot_index];
    void *f = rt->hal->file_open(slot->path, "rb");
    if (!f) {
        fxp_strlcpy(rt->last_error, "OPEN FAILED", sizeof(rt->last_error));
        return -1;
    }

    reset_pools(rt);
    uint32_t payload_bytes = slot->file_bytes - (uint32_t)sizeof(struct fxp_manifest);
    size_t staging_avail = fxp_tlsf_avail(&rt->pool_vram);
    uint8_t *staging = (uint8_t *)fxp_tlsf_alloc(&rt->pool_vram, payload_bytes, 16u);
    if (!staging || payload_bytes > staging_avail) {
        rt->hal->file_close(f);
        reset_pools(rt);
        fxp_strlcpy(rt->last_error, "FXP TOO LARGE", sizeof(rt->last_error));
        return -1;
    }

    struct fxp_manifest *m = &rt->manifest_tmp;
    if (rt->hal->file_read(m, sizeof(*m), f) != sizeof(*m) || !validate_manifest_hdr(m)) {
        rt->hal->file_close(f);
        reset_pools(rt);
        fxp_strlcpy(rt->last_error, "BAD MANIFEST", sizeof(rt->last_error));
        return -1;
    }

    if (rt->hal->file_read(staging, payload_bytes, f) != payload_bytes) {
        rt->hal->file_close(f);
        reset_pools(rt);
        fxp_strlcpy(rt->last_error, "READ FAILED", sizeof(rt->last_error));
        return -1;
    }
    rt->hal->file_close(f);

    if (fxp_crc32(staging, payload_bytes) != m->payload_crc32) {
        reset_pools(rt);
        fxp_strlcpy(rt->last_error, "PAYLOAD CRC ERROR", sizeof(rt->last_error));
        return -1;
    }

    uint32_t ui_rel = m->ui_offset - (uint32_t)sizeof(struct fxp_manifest);
    uint32_t code_rel = m->code_offset - (uint32_t)sizeof(struct fxp_manifest);
    if (ui_rel + m->ui_size > payload_bytes || code_rel + m->code_size > payload_bytes) {
        reset_pools(rt);
        fxp_strlcpy(rt->last_error, "OFFSET OUT OF RANGE", sizeof(rt->last_error));
        return -1;
    }

    if (!rt->ui_store_base || m->ui_size > rt->ui_store_cap) {
        reset_pools(rt);
        fxp_strlcpy(rt->last_error, "UI SCHEMA TOO LARGE", sizeof(rt->last_error));
        return -1;
    }
    uint8_t *ui_dst = rt->ui_store_base;
    mem_copy(ui_dst, staging + ui_rel, m->ui_size);

    const struct fxp_ui_bin_header *hdr = (const struct fxp_ui_bin_header *)ui_dst;
    size_t expected_ui = sizeof(struct fxp_ui_bin_header) +
                         hdr->page_count * sizeof(struct fxp_ui_page_def) +
                         hdr->softkey_count * sizeof(struct fxp_ui_softkey_def) +
                         hdr->widget_count * sizeof(struct fxp_ui_widget_def);
    if (hdr->magic != FXP_UI_MAGIC || hdr->version != FXP_UI_VERSION || expected_ui != m->ui_size) {
        reset_pools(rt);
        fxp_strlcpy(rt->last_error, "INVALID UI SCHEMA", sizeof(rt->last_error));
        return -1;
    }

    rt->session_gen++;
    rt->active_manifest = *m;
    rt->ui_blob = ui_dst;
    rt->ui_blob_size = m->ui_size;
    rt->ui_hdr = hdr;
    rt->ui_pages = (const struct fxp_ui_page_def *)(ui_dst + sizeof(*hdr));
    rt->ui_softkeys = (const struct fxp_ui_softkey_def *)(rt->ui_pages + hdr->page_count);
    rt->ui_widgets = (const struct fxp_ui_widget_def *)(rt->ui_softkeys + hdr->softkey_count);

    mem_zero(rt->int_states, sizeof(rt->int_states));
    mem_zero(rt->str_states, sizeof(rt->str_states));
    mem_zero(rt->lists, sizeof(rt->lists));
    mem_zero(rt->canvases, sizeof(rt->canvases));
    mem_zero(rt->softkey_ov, sizeof(rt->softkey_ov));
    rt->badge_text[0] = '\0';
    rt->page_depth = 0u;
    rt->modal_type = FXP_MODAL_NONE;
    rt->pending_exit = 0u;
    rt->rx_enabled = 0u;
    rt->tx_owned = 0u;
    rt->swr_owned = 0u;
    rt->key_passthrough_mask = 0u;
    rt->touch_active = 0u;
    rt->touch_widget_id = 0u;
    rt->picker_on_highlight = NULL;
    rt->picker_user = NULL;

    rt->dial_modes[FXP_DIAL_MAIN] = FXP_DIAL_ROUTE_RADIO_HUD;
    rt->dial_modes[FXP_DIAL_FUNC] = FXP_DIAL_ROUTE_HOST_FOCUS;
    rt->dial_modes[FXP_DIAL_SUB]  = (m->capabilities & FXP_CAP_KNOB_CAPTURE)
                                    ? FXP_DIAL_ROUTE_PLUGIN : FXP_DIAL_ROUTE_RADIO_HUD;
    rt->dial_modes[FXP_DIAL_VOL]  = FXP_DIAL_ROUTE_RADIO_HUD;
    rt->dial_modes[FXP_DIAL_SQL]  = FXP_DIAL_ROUTE_RADIO_HUD;

    const struct fxp_plugin_entry *entry =
        rt->hal->load_plugin_entry(m, staging + code_rel, m->code_size, slot->path);
    reset_pools(rt);
    if (!entry || entry->abi_version != FXP_ABI_VERSION || !entry->on_init) {
        fxp_strlcpy(rt->last_error, "ENTRY LOAD FAILED", sizeof(rt->last_error));
        return -1;
    }

    if (rt->hal->set_sample_rate) {
        uint32_t rate = m->sample_rate_hz ? (uint32_t)m->sample_rate_hz : 16000u;
        rt->hal->set_sample_rate(rate);
    }

    rt->active_entry = entry;
    api_push_page(hdr->root_page_id);
    rt->screen_state = FXP_SCREEN_RUNNING;
    g_rt = rt;
    if (entry->on_init(&g_host_api) != 0) {
        fxp_host_stop_active(rt);
        fxp_strlcpy(rt->last_error, "PLUGIN INIT FAILED", sizeof(rt->last_error));
        return -1;
    }
    mark_dirty_full(rt);
    return 0;
}

int fxp_host_launch_by_id(struct fxp_host_runtime *rt, const char *plugin_id)
{
    for (unsigned i = 0u; i < rt->app_count; ++i) {
        if (str_eq(rt->apps[i].manifest.plugin_id, plugin_id))
            return fxp_host_launch_slot(rt, i);
    }
    return -1;
}

void fxp_host_stop_active(struct fxp_host_runtime *rt)
{
    if (rt->screen_state != FXP_SCREEN_RUNNING)
        return;
    rt->session_gen++;
    if (rt->hal->worker_cancel)
        rt->hal->worker_cancel();
    if (rt->rx_enabled && rt->hal->rx_enable)
        rt->hal->rx_enable(0);
    if (rt->tx_owned && rt->hal->tx_abort)
        rt->hal->tx_abort();
    if (rt->hal->cw_abort)
        rt->hal->cw_abort();
    if (rt->hal->set_split_hz)
        rt->hal->set_split_hz(0, 0ull);
    if (rt->swr_owned) {
        if (rt->hal->swr_stop)
            rt->hal->swr_stop();
        if (rt->hal->swr_close)
            rt->hal->swr_close();
    }
    rt->swr_owned = 0u;
    if (rt->active_entry && rt->active_entry->on_stop)
        rt->active_entry->on_stop();
    if (rt->hal->unload_plugin_entry)
        rt->hal->unload_plugin_entry();

    rt->active_entry = NULL;
    rt->ui_hdr = NULL;
    rt->rx_enabled = 0u;
    rt->tx_owned = 0u;
    rt->modal_type = FXP_MODAL_NONE;
    rt->pending_exit = 0u;
    rt->badge_text[0] = '\0';
    rt->picker_on_highlight = NULL;
    rt->picker_user = NULL;
    reset_pools(rt);
    rt->screen_state = FXP_SCREEN_LAUNCHER;
    mark_dirty_full(rt);
}

void fxp_host_tick(struct fxp_host_runtime *rt)
{
    if (rt->screen_state != FXP_SCREEN_RUNNING || !rt->active_entry)
        return;
    g_rt = rt;
    uint32_t now = rt->hal->now_ms();

    if (rt->hud_was_active && rt->hud_until_ms <= now) {
        rt->hud_was_active = 0u;
        rt->dirty_topbar = 1u;
        union_dirty_rect(rt, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H);
    }
    if (rt->toast_was_active && rt->toast_until_ms <= now) {
        rt->toast_was_active = 0u;
        mark_dirty_full(rt);
    }

    if (rt->hal->get_radio_state) {
        struct fxp_radio_state cur;
        rt->hal->get_radio_state(&cur);
        if (cur.vfo_a_hz != rt->last_radio.vfo_a_hz ||
            cur.vfo_b_hz != rt->last_radio.vfo_b_hz ||
            cur.mode != rt->last_radio.mode ||
            cur.is_tx != rt->last_radio.is_tx ||
            cur.split_enabled != rt->last_radio.split_enabled ||
            cur.filter_hz != rt->last_radio.filter_hz) {
            rt->last_radio = cur;
            dispatch_event(rt, FXP_EV_RADIO_CHANGED, 0u, (int32_t)cur.mode, NULL);
            rt->dirty_topbar = 1u;
            union_dirty_rect(rt, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H);
        }
    }
    if (rt->active_entry->on_tick)
        rt->active_entry->on_tick(now);
    if (rt->pending_exit)
        fxp_host_stop_active(rt);
}

void fxp_host_push_rx_pcm(struct fxp_host_runtime *rt, const int16_t *pcm,
                          size_t count, uint32_t first_sample, uint32_t dma_irq_us)
{
    if (rt->screen_state != FXP_SCREEN_RUNNING || !rt->rx_enabled || !rt->active_entry ||
        !rt->active_entry->on_audio_rx)
        return;
    g_rt = rt;
    rt->active_entry->on_audio_rx(pcm, count, first_sample, dma_irq_us);
}

size_t fxp_host_pull_tx_pcm(struct fxp_host_runtime *rt, int16_t *pcm_out,
                            size_t max_samples, uint32_t tx_sample_pos)
{
    if (!rt || rt->screen_state != FXP_SCREEN_RUNNING || !rt->active_entry ||
        !rt->active_entry->on_audio_tx || !pcm_out || max_samples == 0u)
        return 0u;
    g_rt = rt;
    return rt->active_entry->on_audio_tx(pcm_out, max_samples, tx_sample_pos);
}

/* ---- Input Routing (Touch, Panel Keys, Rotary Dials) ------------------- */

static const struct fxp_ui_softkey_def *softkey_for_slot(const struct fxp_host_runtime *rt,
                                                         uint16_t page_id, uint8_t slot)
{
    if (!rt->ui_hdr)
        return NULL;
    for (uint16_t i = 0u; i < rt->ui_hdr->softkey_count; ++i) {
        if (rt->ui_softkeys[i].page_id == page_id && rt->ui_softkeys[i].slot == slot)
            return &rt->ui_softkeys[i];
    }
    return NULL;
}

static void handle_back_action(struct fxp_host_runtime *rt, uint8_t key_action)
{
    if (rt->modal_type != FXP_MODAL_NONE) {
        uint16_t cb = rt->modal_cb_event;
        uint8_t mt = rt->modal_type;
        rt->modal_type = FXP_MODAL_NONE;
        if (mt == FXP_MODAL_PICKER) {
            rt->picker_on_highlight = NULL;
            rt->picker_user = NULL;
            if (cb)
                dispatch_event(rt, FXP_EV_FILE_PICKED, cb, 0, NULL);
        } else if (mt == FXP_MODAL_CONFIRM && cb) {
            dispatch_event(rt, FXP_EV_CONFIRM_RESULT, cb, 0, NULL);
        }
        mark_dirty_full(rt);
        return;
    }
    if (rt->screen_state == FXP_SCREEN_LAUNCHER) {
        rt->screen_state = FXP_SCREEN_INACTIVE;
        if (rt->hal->on_host_exit)
            rt->hal->on_host_exit();
        return;
    }
    if (key_action == FXP_KEY_LONG_PRESS) {
        fxp_host_stop_active(rt);
        return;
    }
    if (rt->page_depth > 1u) {
        api_pop_page();
        return;
    }
    if (rt->active_manifest.flags & FXP_FLAG_INTERCEPT_BACK) {
        dispatch_event(rt, FXP_EV_BACK_REQUEST, 0u, 0, NULL);
        if (rt->pending_exit)
            fxp_host_stop_active(rt);
    } else {
        fxp_host_stop_active(rt);
    }
}

static void step_widget_value(struct fxp_host_runtime *rt, const struct fxp_ui_widget_def *w, int32_t dir)
{
    if (!w || w->state_id >= FXP_HOST_MAX_STATES)
        return;
    int32_t v = rt->int_states[w->state_id];
    if (w->type == FXP_W_TOGGLE) {
        v = v ? 0 : 1;
    } else if (w->type == FXP_W_SELECT) {
        int32_t cnt = w->max_val + 1;
        if (cnt <= 0) cnt = 1;
        v = (v + dir + cnt) % cnt;
    } else if (w->type == FXP_W_STEPPER) {
        int32_t step = w->step_val ? w->step_val : 1;
        v += dir * step;
        if (v < w->min_val) v = w->min_val;
        if (v > w->max_val) v = w->max_val;
    }
    rt->int_states[w->state_id] = v;
    if (w->event_id)
        dispatch_event(rt, FXP_EV_VALUE_CHANGED, w->event_id, v, NULL);
    mark_widget_dirty(rt, w->widget_id);
}

static void activate_widget(struct fxp_host_runtime *rt, const struct fxp_ui_widget_def *w,
                            int local_x, int local_y, int width)
{
    if (!w)
        return;
    switch (w->type) {
    case FXP_W_BUTTON:
        if (w->event_id)
            dispatch_event(rt, FXP_EV_ACTION, w->event_id, 0, NULL);
        break;
    case FXP_W_TOGGLE:
    case FXP_W_SELECT:
        step_widget_value(rt, w, 1);
        break;
    case FXP_W_STEPPER:
        step_widget_value(rt, w, (local_x >= width / 2) ? 1 : -1);
        break;
    case FXP_W_TEXT_INPUT:
        api_open_keyboard(w->event_id ? w->event_id : w->state_id, w->label,
                          rt->str_states[w->state_id], (uint8_t)w->max_val, (uint32_t)w->step_val, NULL);
        rt->focused_widget_id = w->widget_id;
        break;
    case FXP_W_LIST: {
        struct fxp_list_store *l = find_or_alloc_list(rt, w->widget_id);
        if (l && l->count > 0u) {
            int row = l->scroll + (local_y - 24) / 22;
            if (row >= 0 && row < (int)l->count) {
                l->selected = (int16_t)row;
                if (w->event_id)
                    dispatch_event(rt, FXP_EV_LIST_SELECT, w->event_id, row, l->rows[row].text);
            }
        }
        break;
    }
    default:
        break;
    }
    mark_widget_dirty(rt, w->widget_id);
}

static const char *const KB_ROWS[3][10] = {
    { "1", "2", "3", "4", "5", "6", "7", "8", "9", "0" },
    { "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P" },
    { "A", "S", "D", "F", "G", "H", "J", "K", "L", "-" },
};
static const char *const KB_ROW3[10] = { "Z", "X", "C", "V", "B", "N", "M", "/", ".", "CLR" };

static int parse_macro_btn(const char *macro_row, unsigned idx, char *out, size_t cap)
{
    if (!macro_row || !macro_row[0])
        return 0;
    unsigned cur = 0u;
    const char *start = macro_row;
    for (const char *p = macro_row; ; ++p) {
        if (*p == '|' || *p == '\0') {
            if (cur == idx) {
                size_t len = (size_t)(p - start);
                if (len == 0u)
                    return 0;
                if (len >= cap) len = cap - 1u;
                mem_copy(out, start, len);
                out[len] = '\0';
                return 1;
            }
            if (*p == '\0')
                break;
            ++cur;
            start = p + 1;
        }
    }
    return 0;
}

static unsigned count_macro_btns(const char *macro_row)
{
    if (!macro_row || !macro_row[0])
        return 0u;
    unsigned cnt = 1u;
    for (const char *p = macro_row; *p; ++p) {
        if (*p == '|')
            ++cnt;
    }
    return cnt > 6u ? 6u : cnt;
}

static int kb_append_char(struct fxp_host_runtime *rt, char ch)
{
    uint32_t kb_mode = rt->kb_flags & 0x0Fu;
    if (kb_mode == FXP_KB_NUMERIC && (ch < '0' || ch > '9') && ch != '.') {
        host_beep(rt, 3u);
        return 0;
    }
    if (rt->kb_flags & FXP_KB_STREAM_CHAR) {
        if (rt->kb_len < rt->kb_max_len) {
            rt->kb_buf[rt->kb_len++] = ch;
            rt->kb_buf[rt->kb_len] = '\0';
        }
        dispatch_event(rt, FXP_EV_KB_KEY, rt->modal_cb_event, (int32_t)(unsigned char)ch, NULL);
        return 1;
    }
    if (rt->kb_len < rt->kb_max_len) {
        rt->kb_buf[rt->kb_len++] = ch;
        rt->kb_buf[rt->kb_len] = '\0';
        return 1;
    }
    host_beep(rt, 3u);
    return 0;
}

static int handle_modal_touch(struct fxp_host_runtime *rt, int x, int y)
{
    int hit = 0;
    if (rt->modal_type == FXP_MODAL_INFO) {
        if (y >= 360 || x < 120 || x > 680) {
            rt->modal_type = FXP_MODAL_NONE;
            hit = 1;
        }
        mark_dirty_full(rt);
        return hit;
    }
    if (rt->modal_type == FXP_MODAL_CONFIRM) {
        if (y >= 280 && y <= 332) {
            uint16_t ev = rt->modal_cb_event;
            if (x >= 210 && x <= 380) {
                rt->modal_type = FXP_MODAL_NONE;
                dispatch_event(rt, FXP_EV_CONFIRM_RESULT, ev, 1, NULL);
                hit = 1;
            } else if (x >= 420 && x <= 590) {
                rt->modal_type = FXP_MODAL_NONE;
                dispatch_event(rt, FXP_EV_CONFIRM_RESULT, ev, 0, NULL);
                hit = 1;
            }
        }
        mark_dirty_full(rt);
        return hit;
    }
    if (rt->modal_type == FXP_MODAL_PICKER) {
        if (y >= 112 && y < 352 && x >= 110 && x <= 690) {
            unsigned row = (unsigned)(y - 112) / 40u;
            unsigned idx = rt->picker_page * 6u + row;
            if (idx < rt->picker_count) {
                if (rt->picker_selected != idx) {
                    rt->picker_selected = (uint16_t)idx;
                    notify_picker_highlight(rt);
                }
                hit = 1;
            }
        } else if (y >= 364 && y <= 412) {
            if (x >= 110 && x <= 230 && rt->picker_page > 0u) {
                --rt->picker_page;
                rt->picker_selected = (uint16_t)(rt->picker_page * 6u);
                notify_picker_highlight(rt);
                hit = 1;
            } else if (x >= 244 && x <= 364 && (rt->picker_page + 1u) * 6u < rt->picker_count) {
                ++rt->picker_page;
                rt->picker_selected = (uint16_t)(rt->picker_page * 6u);
                notify_picker_highlight(rt);
                hit = 1;
            } else if (x >= 420 && x <= 548) {
                rt->modal_type = FXP_MODAL_NONE;
                rt->picker_on_highlight = NULL;
                rt->picker_user = NULL;
                dispatch_event(rt, FXP_EV_FILE_PICKED, rt->modal_cb_event, 0, NULL);
                hit = 1;
            } else if (x >= 562 && x <= 690 && rt->picker_selected < rt->picker_count) {
                char chosen[FXP_HOST_PICKER_NAME];
                fxp_strlcpy(chosen, rt->picker_names[rt->picker_selected], sizeof(chosen));
                rt->modal_type = FXP_MODAL_NONE;
                rt->picker_on_highlight = NULL;
                rt->picker_user = NULL;
                dispatch_event(rt, FXP_EV_FILE_PICKED, rt->modal_cb_event,
                               (int32_t)rt->picker_selected, chosen);
                hit = 1;
            }
        }
        mark_dirty_full(rt);
        return hit;
    }
    if (rt->modal_type == FXP_MODAL_KEYBOARD) {
        int half = (rt->kb_flags & FXP_KB_HALF_BOTTOM) != 0u;
        int keys_y = half ? 276 : 144;
        int row_h = half ? 38 : 50;
        int act_y = keys_y + 4 * row_h + 6;
        int act_h = half ? 36 : 54;

        /* Macro bar in half-bottom mode (or above keys when present) */
        unsigned mc = count_macro_btns(rt->kb_macro_row);
        int macro_y = half ? 242 : 108;
        if (mc > 0u && y >= macro_y && y < macro_y + 30 && x >= 40 && x < 760) {
            unsigned bw = 720u / mc;
            unsigned idx = (unsigned)(x - 40) / bw;
            if (idx < mc) {
                char mtxt[16];
                if (parse_macro_btn(rt->kb_macro_row, idx, mtxt, sizeof(mtxt))) {
                    if ((rt->kb_flags & FXP_KB_STREAM_CHAR) && rt->kb_len > 0u && rt->kb_len < rt->kb_max_len)
                        rt->kb_buf[rt->kb_len++] = ' ';
                    for (size_t i = 0u; mtxt[i] && rt->kb_len < rt->kb_max_len; ++i)
                        rt->kb_buf[rt->kb_len++] = mtxt[i];
                    rt->kb_buf[rt->kb_len] = '\0';
                    if (rt->kb_flags & FXP_KB_STREAM_CHAR)
                        dispatch_event(rt, FXP_EV_KB_KEY, rt->modal_cb_event, 0, mtxt);
                    hit = 1;
                }
            }
            mark_dirty_full(rt);
            return hit;
        }

        if (y >= keys_y && y < keys_y + 4 * row_h && x >= 40 && x < 760) {
            unsigned r = (unsigned)(y - keys_y) / (unsigned)row_h;
            unsigned c = (unsigned)(x - 40) / 72u;
            if (r < 3u) {
                hit = kb_append_char(rt, KB_ROWS[r][c][0]);
            } else {
                const char *lbl = KB_ROW3[c];
                if (str_eq(lbl, "CLR")) {
                    rt->kb_len = 0u;
                    rt->kb_buf[0] = '\0';
                    if (rt->kb_flags & FXP_KB_STREAM_CHAR)
                        dispatch_event(rt, FXP_EV_KB_KEY, rt->modal_cb_event, 0x1Bu, NULL);
                    hit = 1;
                } else {
                    hit = kb_append_char(rt, lbl[0]);
                }
            }
        } else if (y >= act_y && y <= act_y + act_h) {
            if (x >= 40 && x <= 180) {
                if (rt->kb_len > 0u)
                    rt->kb_buf[--rt->kb_len] = '\0';
                if (rt->kb_flags & FXP_KB_STREAM_CHAR)
                    dispatch_event(rt, FXP_EV_KB_KEY, rt->modal_cb_event, '\b', NULL);
                hit = 1;
            } else if (x >= 194 && x <= 410) {
                hit = kb_append_char(rt, ' ');
            } else if (x >= 426 && x <= 576) {
                rt->modal_type = FXP_MODAL_NONE;
                hit = 1;
            } else if (x >= 590 && x <= 760) {
                uint16_t ev = rt->modal_cb_event;
                char out[FXP_HOST_STR_CAP];
                fxp_strlcpy(out, rt->kb_buf, sizeof(out));
                if (rt->focused_widget_id) {
                    const struct fxp_ui_widget_def *fw = find_widget(rt, rt->focused_widget_id);
                    if (fw && fw->type == FXP_W_TEXT_INPUT && fw->state_id < FXP_HOST_MAX_STATES)
                        fxp_strlcpy(rt->str_states[fw->state_id], out, FXP_HOST_STR_CAP);
                }
                rt->modal_type = FXP_MODAL_NONE;
                dispatch_event(rt, FXP_EV_TEXT_SUBMIT, ev, 0, out);
                hit = 1;
            }
        }
        mark_dirty_full(rt);
    }
    return hit;
}

void fxp_host_on_touch(struct fxp_host_runtime *rt, int x, int y, uint8_t action)
{
    g_rt = rt;
    if (rt->screen_state == FXP_SCREEN_INACTIVE)
        return;

    if (rt->screen_state == FXP_SCREEN_RUNNING && rt->modal_type == FXP_MODAL_NONE &&
        rt->touch_active && rt->touch_widget_id) {
        const struct fxp_ui_widget_def *cw = find_widget(rt, rt->touch_widget_id);
        if (cw && cw->type == FXP_W_CANVAS && action != FXP_TOUCH_DOWN) {
            for (uint16_t i = 0u; i < rt->ui_hdr->widget_count && i < FXP_HOST_MAX_WIDGETS; ++i) {
                if (rt->ui_widgets[i].widget_id == cw->widget_id) {
                    int lx = x - rt->resolved_rects[i].x;
                    int ly = y - rt->resolved_rects[i].y;
                    if (lx < 0) lx = 0;
                    if (ly < 0) ly = 0;
                    if (lx >= rt->resolved_rects[i].w) lx = rt->resolved_rects[i].w - 1;
                    if (ly >= rt->resolved_rects[i].h) ly = rt->resolved_rects[i].h - 1;
                    dispatch_event(rt, FXP_EV_CANVAS_TOUCH, cw->widget_id,
                                   FXP_CANVAS_TOUCH_PACK(action, lx, ly), NULL);
                    break;
                }
            }
            if (action == FXP_TOUCH_UP) {
                rt->touch_active = 0u;
                rt->touch_widget_id = 0u;
            }
            return;
        }
    }

    if (action == FXP_TOUCH_UP) {
        rt->touch_active = 0u;
        rt->touch_widget_id = 0u;
        return;
    }
    if (action != FXP_TOUCH_DOWN)
        return;

    if (rt->modal_type != FXP_MODAL_NONE) {
        if (handle_modal_touch(rt, x, y))
            host_beep(rt, 1u);
        return;
    }

    if (rt->screen_state == FXP_SCREEN_LAUNCHER) {
        if (y >= FXP_SOFTBAR_Y) {
            unsigned slot = (unsigned)x / (FXP_SCREEN_W / 6u);
            if (slot == 0u) {
                host_beep(rt, 1u);
                handle_back_action(rt, FXP_KEY_PRESS);
            } else if (slot == 1u && rt->app_selected < rt->app_count) {
                host_beep(rt, fxp_host_launch_slot(rt, rt->app_selected) == 0 ? 1u : 3u);
            } else if (slot == 2u && rt->app_selected < rt->app_count) {
                host_beep(rt, 1u);
                fxp_strlcpy(rt->pinned_plugin_id,
                            rt->apps[rt->app_selected].manifest.plugin_id,
                            sizeof(rt->pinned_plugin_id));
                api_toast("PINNED AS QUICK LAUNCH", 1500u);
            } else if (slot == 3u && rt->app_selected < rt->app_count) {
                host_beep(rt, 1u);
                rt->modal_type = FXP_MODAL_INFO;
                mark_dirty_full(rt);
            } else if (slot == 4u) {
                host_beep(rt, 1u);
                fxp_host_scan_plugins(rt);
                api_toast("PLUGINS RESCANNED", 1200u);
            }
            return;
        }
        if (y >= 54 && y < 414 && x >= 24 && x < 776) {
            unsigned col = (unsigned)(x - 24) / 254u;
            unsigned row = (unsigned)(y - 54) / 182u;
            if (col < 3u && row < 2u) {
                unsigned idx = rt->launcher_page * 6u + row * 3u + col;
                if (idx < rt->app_count) {
                    if (rt->app_selected == idx)
                        host_beep(rt, fxp_host_launch_slot(rt, idx) == 0 ? 1u : 3u);
                    else {
                        host_beep(rt, 1u);
                        rt->app_selected = (uint16_t)idx;
                        mark_dirty_full(rt);
                    }
                }
            }
        }
        return;
    }

    uint16_t cur_page = api_current_page();
    const struct fxp_ui_page_def *pdef = find_page(rt, cur_page);

    if (!(pdef && (pdef->flags & FXP_PAGE_FLAG_HIDE_SOFTBAR)) && y >= FXP_SOFTBAR_Y) {
        uint8_t slot = (uint8_t)((unsigned)x * 6u / FXP_SCREEN_W);
        if (slot > 5u) slot = 5u;
        const struct fxp_ui_softkey_def *sk = softkey_for_slot(rt, cur_page, slot);
        if (sk) {
            host_beep(rt, 1u);
            if (sk->event_id == 0u && slot == 0u)
                handle_back_action(rt, FXP_KEY_PRESS);
            else if (sk->event_id)
                dispatch_event(rt, FXP_EV_ACTION, sk->event_id, slot, sk->label);
            if (rt->pending_exit)
                fxp_host_stop_active(rt);
        }
        return;
    }

    resolve_ui_rects(rt, cur_page);
    for (int i = (int)rt->ui_hdr->widget_count - 1; i >= 0; --i) {
        if (i >= FXP_HOST_MAX_WIDGETS)
            continue;
        const struct fxp_ui_widget_def *w = &rt->ui_widgets[i];
        if (w->page_id != cur_page || w->type <= FXP_W_COL)
            continue;
        struct fxp_rect r = rt->resolved_rects[i];
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
            if (w->type == FXP_W_CANVAS) {
                /* Silent on canvas touch; plugins play_beep() selectively when appropriate */
                rt->touch_active = 1u;
                rt->touch_widget_id = w->widget_id;
                dispatch_event(rt, FXP_EV_CANVAS_TOUCH, w->widget_id,
                               FXP_CANVAS_TOUCH_PACK(FXP_TOUCH_DOWN, x - r.x, y - r.y), NULL);
                return;
            }
            if (w->type >= FXP_W_BUTTON) {
                host_beep(rt, 1u);
                rt->focused_widget_id = w->widget_id;
                activate_widget(rt, w, x - r.x, y - r.y, r.w);
                return;
            }
        }
    }
}

void fxp_host_on_key(struct fxp_host_runtime *rt, uint16_t key_code, uint8_t action)
{
    g_rt = rt;
    if (rt->screen_state == FXP_SCREEN_INACTIVE)
        return;
    if (key_code == FXP_KEY_PWR_LOCK || key_code == FXP_KEY_SDX) {
        if (rt->hal->forward_key)
            rt->hal->forward_key(key_code, action);
        return;
    }
    if (key_code == FXP_KEY_BACK) {
        if (action == FXP_KEY_PRESS || action == FXP_KEY_LONG_PRESS) {
            host_beep(rt, 1u);
            handle_back_action(rt, action);
        }
        return;
    }
    if (rt->screen_state == FXP_SCREEN_LAUNCHER) {
        if (key_code == FXP_KEY_FUNC && action == FXP_KEY_PRESS && rt->app_selected < rt->app_count)
            host_beep(rt, fxp_host_launch_slot(rt, rt->app_selected) == 0 ? 1u : 3u);
        return;
    }
    if (rt->modal_type != FXP_MODAL_NONE)
        return;

    unsigned idx = key_code - 0x0300u;
    if (idx < 32u && (rt->key_passthrough_mask & (1u << idx))) {
        if (rt->hal->forward_key)
            rt->hal->forward_key(key_code, action);
        return;
    }

    if (key_code == FXP_KEY_FUNC && action == FXP_KEY_PRESS && rt->focused_widget_id) {
        const struct fxp_ui_widget_def *fw = find_widget(rt, rt->focused_widget_id);
        if (fw && (fw->type == FXP_W_STEPPER || fw->type == FXP_W_SELECT || fw->type == FXP_W_LIST)) {
            host_beep(rt, 1u);
            rt->focus_locked = (uint8_t)!rt->focus_locked;
            mark_widget_dirty(rt, fw->widget_id);
            return;
        }
        if (fw) {
            host_beep(rt, 1u);
            activate_widget(rt, fw, 0, 0, 1);
            return;
        }
    }

    if (action == FXP_KEY_PRESS || action == FXP_KEY_LONG_PRESS)
        host_beep(rt, 1u);
    dispatch_event(rt, FXP_EV_KEY, key_code, action, NULL);
    if (rt->pending_exit)
        fxp_host_stop_active(rt);
}

static void move_focus(struct fxp_host_runtime *rt, int32_t dir)
{
    if (!rt->ui_hdr)
        return;
    uint16_t cur_page = api_current_page();
    uint16_t focusables[FXP_HOST_MAX_WIDGETS];
    unsigned count = 0u;
    int cur_idx = -1;
    for (uint16_t i = 0u; i < rt->ui_hdr->widget_count && i < FXP_HOST_MAX_WIDGETS; ++i) {
        const struct fxp_ui_widget_def *w = &rt->ui_widgets[i];
        if (w->page_id == cur_page && w->type >= FXP_W_BUTTON && w->type <= FXP_W_LIST) {
            if (w->widget_id == rt->focused_widget_id)
                cur_idx = (int)count;
            focusables[count++] = w->widget_id;
        }
    }
    if (count == 0u)
        return;
    uint16_t prev_focus = rt->focused_widget_id;
    if (cur_idx < 0)
        rt->focused_widget_id = focusables[0];
    else {
        int next = (cur_idx + (dir >= 0 ? 1 : -1) + (int)count) % (int)count;
        rt->focused_widget_id = focusables[next];
    }
    mark_widget_dirty(rt, prev_focus);
    mark_widget_dirty(rt, rt->focused_widget_id);
}

void fxp_host_on_dial(struct fxp_host_runtime *rt, uint8_t dial_id, int32_t delta)
{
    g_rt = rt;
    if (rt->screen_state == FXP_SCREEN_INACTIVE || dial_id >= FXP_DIAL_COUNT || delta == 0)
        return;

    if (rt->modal_type == FXP_MODAL_PICKER && rt->picker_count > 0u) {
        int next = (int)rt->picker_selected + (delta > 0 ? 1 : -1);
        if (next < 0) next = (int)rt->picker_count - 1;
        if (next >= (int)rt->picker_count) next = 0;
        if ((uint16_t)next != rt->picker_selected) {
            rt->picker_selected = (uint16_t)next;
            rt->picker_page = (uint16_t)(rt->picker_selected / 6u);
            notify_picker_highlight(rt);
            mark_dirty_full(rt);
        }
        return;
    }

    if (rt->screen_state == FXP_SCREEN_LAUNCHER) {
        if ((dial_id == FXP_DIAL_FUNC || dial_id == FXP_DIAL_MAIN) && rt->app_count > 0u) {
            int next = ((int)rt->app_selected + delta) % (int)rt->app_count;
            if (next < 0) next += (int)rt->app_count;
            rt->app_selected = (uint16_t)next;
            mark_dirty_full(rt);
        }
        return;
    }

    uint8_t route = rt->dial_modes[dial_id];
    if (route == FXP_DIAL_ROUTE_HOST_FOCUS) {
        if (rt->focus_locked && rt->focused_widget_id) {
            const struct fxp_ui_widget_def *fw = find_widget(rt, rt->focused_widget_id);
            step_widget_value(rt, fw, delta);
        } else {
            move_focus(rt, delta);
        }
    } else if (route == FXP_DIAL_ROUTE_RADIO_HUD) {
        if (rt->hal->adjust_radio_dial) {
            char lbl[12] = {0}, val[20] = {0};
            if (rt->hal->adjust_radio_dial(dial_id, delta, lbl, val) == 0 && lbl[0])
                api_show_hud(lbl, val, 1500u);
        }
    } else {
        dispatch_event(rt, FXP_EV_DIAL, dial_id, delta, NULL);
    }
}

/* ---- Full/Dirty Layer 5 Renderer (800x480 RGB565) ---------------------- */

static void draw_topbar(struct fxp_host_runtime *rt, struct fxp_surface *s)
{
    struct fxp_radio_state r;
    mem_zero(&r, sizeof(r));
    if (rt->hal->get_radio_state)
        rt->hal->get_radio_state(&r);
    struct fxp_time_sync ts;
    mem_zero(&ts, sizeof(ts));
    if (rt->hal->get_time_sync)
        rt->hal->get_time_sync(&ts);
    struct fxp_datetime dt;
    fxp_utc_us_to_datetime(&ts, &dt);

    fxp_gfx_fill_rect(s, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H, FXP_COL_TOPBAR);
    fxp_gfx_hline(s, 0, FXP_TOPBAR_H - 1, FXP_SCREEN_W, FXP_COL_BORDER);

    uint16_t st_col = r.is_tx ? FXP_COL_RED : FXP_COL_GREEN;
    fxp_gfx_fill_rect(s, 8, 6, 40, 24, st_col);
    fxp_gfx_text(s, 18, 11, r.is_tx ? "TX" : "RX", 14u, FXP_COL_BLACK, st_col, FXP_GFX_TRANSPARENT);

    char fbuf[20];
    fmt_freq_mhz(r.active_vfo ? r.vfo_b_hz : r.vfo_a_hz, fbuf, sizeof(fbuf));
    fxp_gfx_text(s, 56, 6, fbuf, 24u, FXP_COL_TEXT, FXP_COL_TOPBAR, FXP_GFX_TRANSPARENT);

    const char *mname = mode_name(r.mode);
    fxp_gfx_fill_rect(s, 236, 7, 64, 22, FXP_COL_PANEL_ALT);
    fxp_gfx_rect(s, 236, 7, 64, 22, FXP_COL_ACCENT);
    fxp_gfx_text(s, 244, 11, mname, 14u, FXP_COL_ACCENT, FXP_COL_PANEL_ALT, FXP_GFX_TRANSPARENT);

    fxp_gfx_text(s, 314, 11, r.is_tx ? "PO" : "S ", 14u, FXP_COL_MUTED, FXP_COL_TOPBAR, FXP_GFX_TRANSPARENT);
    fxp_gfx_rect(s, 334, 11, 104, 14, FXP_COL_BORDER);
    unsigned fill_w = r.is_tx ? (r.tx_power_deciwatts > 100u ? 100u : r.tx_power_deciwatts)
                              : (r.s_meter_raw > 100u ? 100u : r.s_meter_raw);
    fxp_gfx_fill_rect(s, 336, 13, (int)fill_w, 10, r.is_tx ? FXP_COL_RED : FXP_COL_GREEN);

    uint32_t now = rt->hal->now_ms();
    if (rt->hud_until_ms > now && rt->hud_label[0]) {
        fxp_gfx_fill_rect(s, 452, 5, 160, 26, FXP_COL_FOCUS);
        fxp_gfx_text(s, 460, 11, rt->hud_label, 14u, FXP_COL_BLACK, FXP_COL_FOCUS, FXP_GFX_TRANSPARENT);
        fxp_gfx_text(s, 514, 11, rt->hud_val, 14u, FXP_COL_BLACK, FXP_COL_FOCUS, FXP_GFX_TRANSPARENT);
    } else if (rt->screen_state == FXP_SCREEN_RUNNING && rt->badge_text[0]) {
        uint16_t bbg = rt->badge_bg ? rt->badge_bg : FXP_COL_PANEL_ALT;
        uint16_t bfg = rt->badge_fg ? rt->badge_fg : FXP_COL_ACCENT;
        fxp_gfx_fill_rect(s, 452, 6, 164, 24, bbg);
        fxp_gfx_rect(s, 452, 6, 164, 24, bfg);
        fxp_gfx_text(s, 460, 11, rt->badge_text, 14u, bfg, bbg, FXP_GFX_TRANSPARENT);
    } else if (rt->screen_state == FXP_SCREEN_RUNNING) {
        fxp_gfx_text(s, 458, 11, rt->active_manifest.title, 14u, FXP_COL_MUTED, FXP_COL_TOPBAR, FXP_GFX_TRANSPARENT);
    } else {
        fxp_gfx_text(s, 462, 11, "FXP V1.1 LAUNCHER", 14u, FXP_COL_FOCUS, FXP_COL_TOPBAR, FXP_GFX_TRANSPARENT);
    }

    char clk[16];
    clk[0] = (char)('0' + (dt.hour / 10u) % 10u);
    clk[1] = (char)('0' + dt.hour % 10u);
    clk[2] = ':';
    clk[3] = (char)('0' + (dt.min / 10u) % 10u);
    clk[4] = (char)('0' + dt.min % 10u);
    clk[5] = ':';
    clk[6] = (char)('0' + (dt.sec / 10u) % 10u);
    clk[7] = (char)('0' + dt.sec % 10u);
    clk[8] = 'Z';
    clk[9] = '\0';
    fxp_gfx_text(s, 712, 11, clk, 14u, dt.gps_locked ? FXP_COL_GREEN : FXP_COL_TEXT,
                 FXP_COL_TOPBAR, FXP_GFX_TRANSPARENT);
}

static void draw_softkey_btn(struct fxp_surface *s, int slot, const char *label,
                             uint8_t style, int active)
{
    int x = slot * (FXP_SCREEN_W / 6) + 3;
    int w = (FXP_SCREEN_W / 6) - 6;
    int y = FXP_SOFTBAR_Y + 5;
    int h = FXP_SOFTBAR_H - 10;
    uint16_t bg = FXP_COL_PANEL_ALT;
    uint16_t border = FXP_COL_BORDER;
    uint16_t fg = FXP_COL_TEXT;

    if (style == FXP_STYLE_PRIMARY) { bg = FXP_RGB565(12, 68, 116); border = FXP_COL_ACCENT; }
    else if (style == FXP_STYLE_DANGER) { bg = FXP_RGB565(128, 22, 22); border = FXP_COL_RED; }
    else if (style == FXP_STYLE_AMBER) { bg = FXP_RGB565(112, 64, 0); border = FXP_COL_AMBER; }
    else if (style == FXP_STYLE_MUTED) { bg = FXP_COL_PANEL; border = FXP_COL_BORDER; fg = FXP_COL_MUTED; }
    if (active) { bg = FXP_COL_FOCUS; fg = FXP_COL_BLACK; border = FXP_COL_TEXT; }

    fxp_gfx_round_card(s, x, y, w, h, 4, bg, bg, border, active);
    int len = (int)fxp_strnlen(label, 16u);
    int tx = x + (w - len * 8) / 2;
    if (tx < x + 4) tx = x + 4;
    fxp_gfx_text(s, tx, y + (h - 14) / 2, label, 14u, fg, bg, FXP_GFX_TRANSPARENT);
}

static void draw_launcher(struct fxp_host_runtime *rt, struct fxp_surface *s)
{
    fxp_gfx_fill_rect(s, 0, FXP_BODY_Y, FXP_SCREEN_W, FXP_BODY_H, FXP_COL_BG);

    char info[64] = "FXP V1.1 NEON/TLSF  |  INSTALLED PLUGINS: ";
    size_t ip = fxp_strnlen(info, sizeof(info));
    fmt_i32((int32_t)rt->app_count, info + ip, sizeof(info) - ip);
    fxp_gfx_text(s, 24, 42, rt->last_error[0] ? rt->last_error : info, 14u,
                 rt->last_error[0] ? FXP_COL_RED : FXP_COL_MUTED, FXP_COL_BG, FXP_GFX_TRANSPARENT);

    for (unsigned idx = 0u; idx < 6u; ++idx) {
        unsigned slot_i = rt->launcher_page * 6u + idx;
        if (slot_i >= rt->app_count)
            break;
        const struct fxp_app_slot *app = &rt->apps[slot_i];
        int col = (int)(idx % 3u);
        int row = (int)(idx / 3u);
        int cx = 24 + col * 254;
        int cy = 62 + row * 176;
        int cw = 242;
        int ch = 166;
        int sel = (slot_i == rt->app_selected);
        uint16_t ctop = sel ? FXP_RGB565(32, 52, 78) : FXP_COL_PANEL;
        uint16_t cbot = sel ? FXP_RGB565(18, 30, 48) : FXP_COL_BG;
        fxp_gfx_round_card(s, cx, cy, cw, ch, 8, ctop, cbot, sel ? FXP_COL_FOCUS : FXP_COL_BORDER, sel);

        fxp_gfx_blit_icon4bpp(s, cx + 12, cy + 12, 2, app->manifest.icon_palette,
                              app->manifest.icon_24x24_4bpp);
        fxp_gfx_text(s, cx + 70, cy + 14, app->manifest.title, 14u, FXP_COL_TEXT, ctop, FXP_GFX_TRANSPARENT);
        fxp_gfx_text(s, cx + 70, cy + 32, app->manifest.version, 14u, FXP_COL_ACCENT, ctop, FXP_GFX_TRANSPARENT);
        char sum[28];
        fxp_strlcpy(sum, app->manifest.summary, sizeof(sum));
        fxp_gfx_text(s, cx + 12, cy + 72, sum, 14u, FXP_COL_MUTED, ctop, FXP_GFX_TRANSPARENT);

        int bx = cx + 12;
        int by = cy + 132;
        uint32_t caps = app->manifest.capabilities;
        static const struct { uint32_t bit; const char *tag; uint16_t col; } cap_tags[] = {
            { FXP_CAP_AUDIO_RX, "RX", FXP_COL_GREEN },
            { FXP_CAP_AUDIO_TX, "TX", FXP_COL_RED },
            { FXP_CAP_RIG_CTRL, "CAT", FXP_COL_ACCENT },
            { FXP_CAP_SD_STORAGE, "SD", FXP_COL_AMBER },
            { FXP_CAP_SWR_SWEEP, "SWR", FXP_COL_FOCUS },
        };
        for (unsigned k = 0u; k < 5u; ++k) {
            if ((caps & cap_tags[k].bit) && bx + 34 <= cx + cw - 8) {
                fxp_gfx_fill_rect(s, bx, by, 34, 20, FXP_COL_PANEL_ALT);
                fxp_gfx_rect(s, bx, by, 34, 20, cap_tags[k].col);
                fxp_gfx_text(s, bx + 5, by + 3, cap_tags[k].tag, 14u, cap_tags[k].col, cbot, FXP_GFX_TRANSPARENT);
                bx += 38;
            }
        }
    }

    fxp_gfx_fill_rect(s, 0, FXP_SOFTBAR_Y, FXP_SCREEN_W, FXP_SOFTBAR_H, FXP_COL_TOPBAR);
    fxp_gfx_hline(s, 0, FXP_SOFTBAR_Y, FXP_SCREEN_W, FXP_COL_BORDER);
    draw_softkey_btn(s, 0, "EXIT", FXP_STYLE_DEFAULT, 0);
    draw_softkey_btn(s, 1, "LAUNCH", FXP_STYLE_PRIMARY, rt->app_count > 0u);
    draw_softkey_btn(s, 2, "PIN AUTO", FXP_STYLE_AMBER, 0);
    draw_softkey_btn(s, 3, "INFO", FXP_STYLE_DEFAULT, 0);
    draw_softkey_btn(s, 4, "REFRESH", FXP_STYLE_DEFAULT, 0);
}

static void extract_select_opt(const char *opts, int32_t idx, char *out, size_t cap)
{
    if (!opts || idx < 0) {
        fxp_strlcpy(out, "---", cap);
        return;
    }
    int32_t cur = 0;
    const char *start = opts;
    for (const char *p = opts; ; ++p) {
        if (*p == '|' || *p == '\0') {
            if (cur == idx) {
                size_t len = (size_t)(p - start);
                if (len >= cap) len = cap - 1u;
                mem_copy(out, start, len);
                out[len] = '\0';
                return;
            }
            if (*p == '\0')
                break;
            ++cur;
            start = p + 1;
        }
    }
    fxp_strlcpy(out, "---", cap);
}

static void draw_list_row_tsv(struct fxp_surface *s, int rx, int ry, int rw, const char *tsv,
                              uint16_t fg, uint16_t tag_565, int ncols)
{
    if (tag_565)
        fxp_gfx_fill_rect(s, rx + 2, ry + 1, 4, 18, tag_565);
    if (ncols <= 1) ncols = 1;
    if (ncols > 5) ncols = 5;
    int col_w = (rw - 16) / ncols;
    const char *p = tsv;
    for (int col = 0; col < ncols && *p; ++col) {
        char cell[32];
        size_t n = 0u;
        while (*p && *p != '\t' && n + 1u < sizeof(cell))
            cell[n++] = *p++;
        cell[n] = '\0';
        if (*p == '\t') ++p;
        int cx = rx + 10 + col * col_w;
        fxp_gfx_text(s, cx, ry + 3, cell, 14u, fg, FXP_COL_BG, FXP_GFX_TRANSPARENT);
    }
}

static void draw_widget(struct fxp_host_runtime *rt, struct fxp_surface *s,
                        const struct fxp_ui_widget_def *w, struct fxp_rect r,
                        const struct fxp_rect *clip_dirty)
{
    int focused = (w->widget_id == rt->focused_widget_id);
    uint16_t border = focused ? FXP_COL_FOCUS : FXP_COL_BORDER;
    int32_t iv = w->state_id < FXP_HOST_MAX_STATES ? rt->int_states[w->state_id] : 0;
    const char *sv = w->state_id < FXP_HOST_MAX_STATES ? rt->str_states[w->state_id] : "";

    switch (w->type) {
    case FXP_W_PANEL: {
        uint16_t bg = w->bg_rgb565 ? w->bg_rgb565 : FXP_COL_PANEL;
        fxp_gfx_fill_rect(s, r.x, r.y, r.w, r.h, bg);
        fxp_gfx_rect(s, r.x, r.y, r.w, r.h, FXP_COL_BORDER);
        if (w->label[0])
            fxp_gfx_text(s, r.x + 8, r.y + 5, w->label, 14u, FXP_COL_ACCENT, bg, FXP_GFX_TRANSPARENT);
        break;
    }
    case FXP_W_LABEL: {
        char buf[64];
        if (w->state_id)
            fmt_with_template(w->aux, iv, sv, buf, sizeof(buf));
        else
            fxp_strlcpy(buf, w->label, sizeof(buf));
        uint16_t fg = w->fg_rgb565 ? w->fg_rgb565 : FXP_COL_TEXT;
        fxp_gfx_fill_rect(s, r.x, r.y, r.w, r.h, w->bg_rgb565 ? w->bg_rgb565 : FXP_COL_PANEL);
        fxp_gfx_text(s, r.x + 4, r.y + (r.h - 14) / 2, buf, 14u, fg, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
        break;
    }
    case FXP_W_METRIC: {
        uint16_t bg = w->bg_rgb565 ? w->bg_rgb565 : FXP_COL_PANEL_ALT;
        uint16_t fg = w->fg_rgb565 ? w->fg_rgb565 : FXP_COL_FOCUS;
        fxp_gfx_round_card(s, r.x, r.y, r.w, r.h, 4, bg, bg, FXP_COL_BORDER, 0);
        fxp_gfx_text(s, r.x + 8, r.y + 4, w->label, 14u, FXP_COL_MUTED, bg, FXP_GFX_TRANSPARENT);
        char val[32];
        fmt_with_template(w->aux, iv, sv, val, sizeof(val));
        fxp_gfx_text(s, r.x + 8, r.y + 22, val, 24u, fg, bg, FXP_GFX_TRANSPARENT);
        break;
    }
    case FXP_W_BUTTON: {
        uint16_t bg = FXP_COL_PANEL_ALT;
        if (w->style == FXP_STYLE_PRIMARY) bg = FXP_RGB565(12, 74, 128);
        else if (w->style == FXP_STYLE_DANGER) bg = FXP_RGB565(136, 20, 20);
        else if (w->style == FXP_STYLE_AMBER) bg = FXP_RGB565(120, 68, 0);
        fxp_gfx_round_card(s, r.x, r.y, r.w, r.h, 4, bg, bg, border, focused);
        int tx = r.x + (r.w - (int)fxp_strnlen(w->label, 24u) * 8) / 2;
        fxp_gfx_text(s, tx < r.x + 4 ? r.x + 4 : tx, r.y + (r.h - 14) / 2,
                     w->label, 14u, FXP_COL_TEXT, bg, FXP_GFX_TRANSPARENT);
        break;
    }
    case FXP_W_TOGGLE: {
        uint16_t bg = FXP_COL_PANEL_ALT;
        fxp_gfx_fill_rect(s, r.x, r.y, r.w, r.h, bg);
        fxp_gfx_rect(s, r.x, r.y, r.w, r.h, border);
        fxp_gfx_text(s, r.x + 8, r.y + (r.h - 14) / 2, w->label, 14u, FXP_COL_TEXT, bg, FXP_GFX_TRANSPARENT);
        uint16_t pill = iv ? FXP_COL_GREEN : FXP_COL_BORDER;
        fxp_gfx_fill_rect(s, r.x + r.w - 46, r.y + 6, 38, r.h - 12, pill);
        fxp_gfx_text(s, r.x + r.w - 39, r.y + (r.h - 14) / 2, iv ? "ON" : "OFF",
                     14u, iv ? FXP_COL_BLACK : FXP_COL_TEXT, pill, FXP_GFX_TRANSPARENT);
        break;
    }
    case FXP_W_SELECT: {
        uint16_t bg = FXP_COL_PANEL_ALT;
        fxp_gfx_fill_rect(s, r.x, r.y, r.w, r.h, bg);
        fxp_gfx_rect(s, r.x, r.y, r.w, r.h, border);
        fxp_gfx_text(s, r.x + 8, r.y + 5, w->label, 14u, FXP_COL_MUTED, bg, FXP_GFX_TRANSPARENT);
        char opt[28];
        extract_select_opt(w->aux, iv, opt, sizeof(opt));
        fxp_gfx_text(s, r.x + 8, r.y + r.h - 19, opt, 14u,
                     (focused && rt->focus_locked) ? FXP_COL_FOCUS : FXP_COL_ACCENT, bg, FXP_GFX_TRANSPARENT);
        fxp_gfx_text(s, r.x + r.w - 18, r.y + r.h - 19, ">", 14u, FXP_COL_MUTED, bg, FXP_GFX_TRANSPARENT);
        break;
    }
    case FXP_W_STEPPER: {
        uint16_t bg = FXP_COL_PANEL_ALT;
        fxp_gfx_fill_rect(s, r.x, r.y, r.w, r.h, bg);
        fxp_gfx_rect(s, r.x, r.y, r.w, r.h, border);
        fxp_gfx_text(s, r.x + 8, r.y + 5, w->label, 14u, FXP_COL_MUTED, bg, FXP_GFX_TRANSPARENT);
        char val[28];
        fmt_with_template(w->aux, iv, NULL, val, sizeof(val));
        fxp_gfx_text(s, r.x + 26, r.y + r.h - 19, val, 14u,
                     (focused && rt->focus_locked) ? FXP_COL_FOCUS : FXP_COL_TEXT, bg, FXP_GFX_TRANSPARENT);
        fxp_gfx_text(s, r.x + 8, r.y + r.h - 19, "-", 14u, FXP_COL_ACCENT, bg, FXP_GFX_TRANSPARENT);
        fxp_gfx_text(s, r.x + r.w - 16, r.y + r.h - 19, "+", 14u, FXP_COL_ACCENT, bg, FXP_GFX_TRANSPARENT);
        break;
    }
    case FXP_W_TEXT_INPUT: {
        uint16_t bg = FXP_RGB565(12, 18, 28);
        fxp_gfx_fill_rect(s, r.x, r.y, r.w, r.h, bg);
        fxp_gfx_rect(s, r.x, r.y, r.w, r.h, border);
        fxp_gfx_text(s, r.x + 8, r.y + 5, w->label, 14u, FXP_COL_MUTED, bg, FXP_GFX_TRANSPARENT);
        const char *txt = sv[0] ? sv : w->aux;
        fxp_gfx_text(s, r.x + 8, r.y + r.h - 19, txt, 14u,
                     sv[0] ? FXP_COL_TEXT : FXP_COL_MUTED, bg, FXP_GFX_TRANSPARENT);
        break;
    }
    case FXP_W_PROGRESS:
    case FXP_W_METER: {
        uint16_t bg = FXP_COL_PANEL_ALT;
        fxp_gfx_fill_rect(s, r.x, r.y, r.w, r.h, bg);
        fxp_gfx_rect(s, r.x, r.y, r.w, r.h, FXP_COL_BORDER);
        fxp_gfx_text(s, r.x + 6, r.y + 4, w->label, 14u, FXP_COL_MUTED, bg, FXP_GFX_TRANSPARENT);
        int32_t maxv = w->max_val > 0 ? w->max_val : 100;
        if (iv < 0) iv = 0;
        if (iv > maxv) iv = maxv;
        int bx = r.x + 6, by = r.y + 20, bw = r.w - 12, bh = r.h - 26;
        if (bh < 8) bh = 8;
        fxp_gfx_fill_rect(s, bx, by, bw, bh, FXP_COL_BLACK);
        int fw = (int)(((int64_t)bw * iv) / maxv);
        uint16_t bar_col = w->fg_rgb565 ? w->fg_rgb565 : FXP_COL_GREEN;
        fxp_gfx_fill_rect(s, bx, by, fw, bh, bar_col);
        break;
    }
    case FXP_W_LIST: {
        uint16_t bg = FXP_RGB565(10, 14, 22);
        fxp_gfx_fill_rect(s, r.x, r.y, r.w, r.h, bg);
        fxp_gfx_rect(s, r.x, r.y, r.w, r.h, border);
        fxp_gfx_fill_rect(s, r.x + 1, r.y + 1, r.w - 2, 22, FXP_COL_PANEL_ALT);
        fxp_gfx_text(s, r.x + 8, r.y + 5, w->label, 14u, FXP_COL_ACCENT, FXP_COL_PANEL_ALT, FXP_GFX_TRANSPARENT);
        struct fxp_list_store *l = NULL;
        for (unsigned i = 0u; i < FXP_HOST_MAX_LISTS; ++i) {
            if (rt->lists[i].widget_id == w->widget_id) {
                l = &rt->lists[i];
                break;
            }
        }
        if (l) {
            int max_rows = (r.h - 26) / 22;
            if (max_rows < 1) max_rows = 1;
            if (l->count > (uint16_t)max_rows && l->scroll + (uint16_t)max_rows < l->count)
                l->scroll = (uint16_t)(l->count - (uint16_t)max_rows);
            for (int row = 0; row < max_rows; ++row) {
                unsigned idx = l->scroll + (unsigned)row;
                if (idx >= l->count)
                    break;
                int ry = r.y + 25 + row * 22;
                if ((int)idx == l->selected)
                    fxp_gfx_fill_rect(s, r.x + 2, ry, r.w - 4, 20, FXP_RGB565(26, 48, 82));
                draw_list_row_tsv(s, r.x, ry, r.w, l->rows[idx].text,
                                  l->rows[idx].fg_rgb565, l->rows[idx].tag_565, w->step_val);
            }
        }
        break;
    }
    case FXP_W_CANVAS: {
        const struct fxp_canvas_binding *cb = NULL;
        for (unsigned i = 0u; i < FXP_HOST_MAX_CANVASES; ++i) {
            if (rt->canvases[i].widget_id == w->widget_id) {
                cb = &rt->canvases[i];
                break;
            }
        }
        if (cb && ((cb->gfx_flags & FXP_CANVAS_DIRECT_DRAW) || !cb->pixels)) {
            if (rt->active_entry && rt->active_entry->on_render) {
                int rx = 0, ry = 0, rw = r.w, rh = r.h;
                if (clip_dirty && !rt->dirty_full) {
                    int x0 = clip_dirty->x > r.x ? clip_dirty->x - r.x : 0;
                    int y0 = clip_dirty->y > r.y ? clip_dirty->y - r.y : 0;
                    int x1 = (clip_dirty->x + clip_dirty->w) < (r.x + r.w) ? (clip_dirty->x + clip_dirty->w - r.x) : r.w;
                    int y1 = (clip_dirty->y + clip_dirty->h) < (r.y + r.h) ? (clip_dirty->y + clip_dirty->h - r.y) : r.h;
                    if (x0 < x1 && y0 < y1) {
                        rx = x0; ry = y0; rw = x1 - x0; rh = y1 - y0;
                    }
                }
                struct fxp_surface sub = {
                    (uint16_t *)s->pixels + r.y * s->stride_px + r.x,
                    (uint16_t)r.w, (uint16_t)r.h, s->stride_px, FXP_FMT_RGB565, 0u
                };
                rt->active_entry->on_render(w->widget_id, &sub, rx, ry, rw, rh);
            } else {
                fxp_gfx_fill_rect(s, r.x, r.y, r.w, r.h, FXP_COL_BLACK);
            }
            rt->canvases[cb - rt->canvases].dirty = 0u;
        } else if (cb && cb->pixels) {
            int dx = r.x, dy = r.y, dw = r.w, dh = r.h;
            if ((cb->gfx_flags & FXP_CANVAS_FIT_ASPECT) && cb->w > 0u && cb->h > 0u) {
                fxp_gfx_fill_rect(s, r.x, r.y, r.w, r.h, FXP_COL_BLACK);
                uint32_t scale_w = ((uint32_t)r.w << 16) / (uint32_t)cb->w;
                uint32_t scale_h = ((uint32_t)r.h << 16) / (uint32_t)cb->h;
                if (scale_w < scale_h) {
                    dw = r.w;
                    dh = (int)(((uint64_t)cb->h * (uint64_t)r.w) / (uint64_t)cb->w);
                    if (dh < 1) dh = 1;
                    if (dh > r.h) dh = r.h;
                } else {
                    dh = r.h;
                    dw = (int)(((uint64_t)cb->w * (uint64_t)r.h) / (uint64_t)cb->h);
                    if (dw < 1) dw = 1;
                    if (dw > r.w) dw = r.w;
                }
                dx = r.x + (r.w - dw) / 2;
                dy = r.y + (r.h - dh) / 2;
            }
            if (cb->format == FXP_FMT_INDEXED8) {
                fxp_gfx_blit_indexed8(s, dx, dy, dw, dh, (const uint8_t *)cb->pixels, cb->w, cb->h);
            } else if ((cb->gfx_flags & FXP_CANVAS_SCALE_BILINEAR) && (dw != cb->w || dh != cb->h)) {
                fxp_gfx_blit_bilinear_rgb565(s, dx, dy, dw, dh, (const uint16_t *)cb->pixels, cb->w, cb->h);
            } else {
                fxp_gfx_blit_rgb565(s, dx, dy, dw, dh, (const uint16_t *)cb->pixels, cb->w, cb->h);
            }
            rt->canvases[cb - rt->canvases].dirty = 0u;
        } else {
            fxp_gfx_fill_rect(s, r.x, r.y, r.w, r.h, FXP_COL_BLACK);
        }
        fxp_gfx_rect(s, r.x, r.y, r.w, r.h, border);
        break;
    }
    default:
        break;
    }
}

static void draw_modals(struct fxp_host_runtime *rt, struct fxp_surface *s)
{
    if (rt->modal_type == FXP_MODAL_INFO && rt->app_selected < rt->app_count) {
        const struct fxp_manifest *m = &rt->apps[rt->app_selected].manifest;
        fxp_gfx_round_card(s, 110, 74, 580, 320, 8, FXP_COL_PANEL, FXP_COL_BG, FXP_COL_FOCUS, 1);
        fxp_gfx_text(s, 134, 92, m->title, 24u, FXP_COL_TEXT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
        fxp_gfx_text(s, 134, 134, m->summary, 14u, FXP_COL_MUTED, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
        fxp_gfx_text(s, 134, 166, "AUTHOR:", 14u, FXP_COL_ACCENT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
        fxp_gfx_text(s, 210, 166, m->author, 14u, FXP_COL_TEXT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
        fxp_gfx_text(s, 134, 192, "ID:", 14u, FXP_COL_ACCENT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
        fxp_gfx_text(s, 210, 192, m->plugin_id, 14u, FXP_COL_TEXT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
        char bbuf[48];
        fmt_with_template("CODE: %d B", (int32_t)m->code_size, NULL, bbuf, sizeof(bbuf));
        fxp_gfx_text(s, 134, 218, bbuf, 14u, FXP_COL_GREEN, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
        fmt_with_template("BSS : %d B", (int32_t)m->bss_size, NULL, bbuf, sizeof(bbuf));
        fxp_gfx_text(s, 134, 240, bbuf, 14u, FXP_COL_GREEN, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
        fxp_gfx_round_card(s, 310, 344, 180, 36, 4, FXP_COL_PANEL_ALT, FXP_COL_PANEL, FXP_COL_FOCUS, 0);
        fxp_gfx_text(s, 376, 355, "CLOSE", 14u, FXP_COL_TEXT, FXP_COL_PANEL_ALT, FXP_GFX_TRANSPARENT);
        return;
    }

    if (rt->modal_type == FXP_MODAL_CONFIRM) {
        fxp_gfx_round_card(s, 170, 140, 460, 210, 8, FXP_COL_PANEL, FXP_COL_BG, FXP_COL_FOCUS, 1);
        fxp_gfx_text(s, 194, 162, rt->modal_title, 24u, FXP_COL_TEXT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
        fxp_gfx_text(s, 194, 212, rt->confirm_body, 14u, FXP_COL_MUTED, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
        fxp_gfx_fill_rect(s, 210, 280, 170, 48, FXP_RGB565(12, 82, 136));
        fxp_gfx_rect(s, 210, 280, 170, 48, FXP_COL_ACCENT);
        fxp_gfx_text(s, 284, 297, "OK", 14u, FXP_COL_TEXT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
        fxp_gfx_fill_rect(s, 420, 280, 170, 48, FXP_COL_PANEL_ALT);
        fxp_gfx_rect(s, 420, 280, 170, 48, FXP_COL_BORDER);
        fxp_gfx_text(s, 480, 297, "CANCEL", 14u, FXP_COL_TEXT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
        return;
    }

    if (rt->modal_type == FXP_MODAL_PICKER) {
        fxp_gfx_round_card(s, 90, 56, 620, 370, 8, FXP_COL_PANEL, FXP_COL_BG, FXP_COL_ACCENT, 0);
        fxp_gfx_text(s, 110, 68, rt->modal_title, 14u, FXP_COL_ACCENT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
        fxp_gfx_text(s, 110, 88, rt->picker_dir, 14u, FXP_COL_MUTED, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
        for (unsigned r = 0u; r < 6u; ++r) {
            unsigned idx = rt->picker_page * 6u + r;
            int ry = 112 + (int)r * 40;
            int sel = (idx == rt->picker_selected);
            uint16_t rbg = sel ? FXP_RGB565(24, 52, 88) : FXP_COL_PANEL_ALT;
            fxp_gfx_fill_rect(s, 110, ry, 580, 34, rbg);
            fxp_gfx_rect(s, 110, ry, 580, 34, sel ? FXP_COL_FOCUS : FXP_COL_BORDER);
            if (idx < rt->picker_count) {
                fxp_gfx_text(s, 122, ry + 10, rt->picker_names[idx], 14u, FXP_COL_TEXT, rbg, FXP_GFX_TRANSPARENT);
                char sz[24];
                fmt_with_template("%d B", (int32_t)rt->picker_sizes[idx], NULL, sz, sizeof(sz));
                fxp_gfx_text(s, 580, ry + 10, sz, 14u, FXP_COL_MUTED, rbg, FXP_GFX_TRANSPARENT);
            }
        }
        fxp_gfx_fill_rect(s, 110, 364, 120, 44, FXP_COL_PANEL_ALT);
        fxp_gfx_rect(s, 110, 364, 120, 44, FXP_COL_BORDER);
        fxp_gfx_text(s, 152, 379, "PREV", 14u, FXP_COL_TEXT, FXP_COL_PANEL_ALT, FXP_GFX_TRANSPARENT);
        fxp_gfx_fill_rect(s, 244, 364, 120, 44, FXP_COL_PANEL_ALT);
        fxp_gfx_rect(s, 244, 364, 120, 44, FXP_COL_BORDER);
        fxp_gfx_text(s, 286, 379, "NEXT", 14u, FXP_COL_TEXT, FXP_COL_PANEL_ALT, FXP_GFX_TRANSPARENT);
        fxp_gfx_fill_rect(s, 420, 364, 128, 44, FXP_COL_PANEL_ALT);
        fxp_gfx_rect(s, 420, 364, 128, 44, FXP_COL_BORDER);
        fxp_gfx_text(s, 460, 379, "CANCEL", 14u, FXP_COL_TEXT, FXP_COL_PANEL_ALT, FXP_GFX_TRANSPARENT);
        fxp_gfx_fill_rect(s, 562, 364, 128, 44, FXP_RGB565(12, 74, 128));
        fxp_gfx_rect(s, 562, 364, 128, 44, FXP_COL_ACCENT);
        fxp_gfx_text(s, 602, 379, "SELECT", 14u, FXP_COL_TEXT, FXP_COL_PANEL_ALT, FXP_GFX_TRANSPARENT);
        return;
    }

    if (rt->modal_type == FXP_MODAL_KEYBOARD) {
        int half = (rt->kb_flags & FXP_KB_HALF_BOTTOM) != 0u;
        if (half) {
            fxp_gfx_fill_rect(s, 0, 212, FXP_SCREEN_W, FXP_SCREEN_H - 212, FXP_COL_PANEL);
            fxp_gfx_hline(s, 0, 212, FXP_SCREEN_W, FXP_COL_FOCUS);
            fxp_gfx_text(s, 40, 218, rt->modal_title, 14u, FXP_COL_ACCENT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
            fxp_gfx_text(s, 240, 218, rt->kb_buf, 14u, FXP_COL_FOCUS, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
        } else {
            fxp_gfx_round_card(s, 24, 48, 752, 376, 8, FXP_COL_PANEL, FXP_COL_BG, FXP_COL_FOCUS, 0);
            fxp_gfx_text(s, 40, 56, rt->modal_title, 14u, FXP_COL_ACCENT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
            fxp_gfx_fill_rect(s, 40, 74, 720, 32, FXP_COL_BLACK);
            fxp_gfx_rect(s, 40, 74, 720, 32, FXP_COL_TEXT);
            fxp_gfx_text(s, 52, 82, rt->kb_buf, 16u, FXP_COL_FOCUS, FXP_COL_BLACK, FXP_GFX_TRANSPARENT);
        }

        unsigned mc = count_macro_btns(rt->kb_macro_row);
        int macro_y = half ? 242 : 108;
        if (mc > 0u) {
            int bw = 720 / (int)mc;
            for (unsigned i = 0u; i < mc; ++i) {
                char mtxt[16];
                if (parse_macro_btn(rt->kb_macro_row, i, mtxt, sizeof(mtxt))) {
                    int mx = 40 + (int)i * bw + 2;
                    fxp_gfx_fill_rect(s, mx, macro_y, bw - 4, 28, FXP_RGB565(18, 62, 108));
                    fxp_gfx_rect(s, mx, macro_y, bw - 4, 28, FXP_COL_ACCENT);
                    fxp_gfx_text(s, mx + 8, macro_y + 7, mtxt, 14u, FXP_COL_TEXT, FXP_COL_PANEL, FXP_GFX_TRANSPARENT);
                }
            }
        }

        int keys_y = half ? 276 : 144;
        int row_h = half ? 38 : 50;
        for (unsigned r = 0u; r < 4u; ++r) {
            for (unsigned c = 0u; c < 10u; ++c) {
                const char *lbl = (r < 3u) ? KB_ROWS[r][c] : KB_ROW3[c];
                int kx = 40 + (int)c * 72 + 2;
                int ky = keys_y + (int)r * row_h + 2;
                int kw = 68, kh = row_h - 4;
                uint16_t kbg = str_eq(lbl, "CLR") ? FXP_RGB565(120, 32, 32) : FXP_COL_PANEL_ALT;
                fxp_gfx_fill_rect(s, kx, ky, kw, kh, kbg);
                fxp_gfx_rect(s, kx, ky, kw, kh, FXP_COL_BORDER);
                int len = (int)fxp_strnlen(lbl, 4u);
                fxp_gfx_text(s, kx + (kw - len * 8) / 2, ky + (kh - 14) / 2, lbl, 14u,
                             FXP_COL_TEXT, kbg, FXP_GFX_TRANSPARENT);
            }
        }
        int act_y = keys_y + 4 * row_h + 6;
        int act_h = half ? 36 : 52;
        int ty = act_y + (act_h - 14) / 2;
        fxp_gfx_fill_rect(s, 40, act_y, 140, act_h, FXP_COL_PANEL_ALT);
        fxp_gfx_rect(s, 40, act_y, 140, act_h, FXP_COL_BORDER);
        fxp_gfx_text(s, 78, ty, "BKSP", 14u, FXP_COL_TEXT, FXP_COL_PANEL_ALT, FXP_GFX_TRANSPARENT);

        fxp_gfx_fill_rect(s, 194, act_y, 216, act_h, FXP_COL_PANEL_ALT);
        fxp_gfx_rect(s, 194, act_y, 216, act_h, FXP_COL_BORDER);
        fxp_gfx_text(s, 282, ty, "SPACE", 14u, FXP_COL_TEXT, FXP_COL_PANEL_ALT, FXP_GFX_TRANSPARENT);

        fxp_gfx_fill_rect(s, 426, act_y, 150, act_h, FXP_COL_PANEL_ALT);
        fxp_gfx_rect(s, 426, act_y, 150, act_h, FXP_COL_BORDER);
        fxp_gfx_text(s, 478, ty, "CANCEL", 14u, FXP_COL_TEXT, FXP_COL_PANEL_ALT, FXP_GFX_TRANSPARENT);

        fxp_gfx_fill_rect(s, 590, act_y, 170, act_h, FXP_RGB565(18, 96, 48));
        fxp_gfx_rect(s, 590, act_y, 170, act_h, FXP_COL_GREEN);
        fxp_gfx_text(s, 666, ty, "OK", 14u, FXP_COL_TEXT, FXP_COL_PANEL_ALT, FXP_GFX_TRANSPARENT);
    }
}

static int rects_intersect(struct fxp_rect a, struct fxp_rect b)
{
    return a.x < (b.x + b.w) && (a.x + a.w) > b.x &&
           a.y < (b.y + b.h) && (a.y + a.h) > b.y;
}

int fxp_host_render_dirty_ex(struct fxp_host_runtime *rt, uint16_t *frame_rgb565,
                              unsigned stride_px, int force_full,
                              const struct fxp_rect *carry_dirty, int carry_topbar,
                              struct fxp_rect *out_cur_dirty,
                              uint8_t *out_cur_valid, uint8_t *out_cur_topbar,
                              uint8_t *out_req_full)
{
    g_rt = rt;
    if (!rt || !frame_rgb565)
        return 0;

    uint32_t now = rt->hal->now_ms();
    int toast_active = (rt->toast_until_ms > now && rt->toast_msg[0] != '\0');
    int req_full = rt->dirty_full || rt->modal_type != FXP_MODAL_NONE ||
                   rt->screen_state == FXP_SCREEN_LAUNCHER || toast_active;
    int cur_valid = (rt->dirty_valid && rt->dirty_rect.w > 0 && rt->dirty_rect.h > 0);
    int cur_topbar = rt->dirty_topbar ? 1 : 0;

    if (!req_full && !cur_valid && !cur_topbar && !rt->dirty_ui) {
        if (out_cur_dirty) {
            out_cur_dirty->x = 0; out_cur_dirty->y = 0; out_cur_dirty->w = 0; out_cur_dirty->h = 0;
        }
        if (out_cur_valid)  *out_cur_valid = 0u;
        if (out_cur_topbar) *out_cur_topbar = 0u;
        if (out_req_full)   *out_req_full = 0u;
        return 0;
    }
    if (!req_full && !cur_valid && !cur_topbar)
        req_full = 1;

    int do_full = (req_full || force_full) ? 1 : 0;
    struct fxp_rect cur_dirty = req_full
        ? (struct fxp_rect){ 0, 0, FXP_SCREEN_W, FXP_SCREEN_H }
        : (cur_valid ? rt->dirty_rect : (struct fxp_rect){ 0, 0, 0, 0 });
    int has_carry = (!do_full && carry_dirty && carry_dirty->w > 0 && carry_dirty->h > 0);

    struct fxp_surface surf = { frame_rgb565, FXP_SCREEN_W, FXP_SCREEN_H, (uint16_t)stride_px, FXP_FMT_RGB565, 0u };

    if (rt->screen_state == FXP_SCREEN_LAUNCHER) {
        draw_topbar(rt, &surf);
        draw_launcher(rt, &surf);
    } else if (rt->screen_state == FXP_SCREEN_RUNNING && rt->ui_hdr) {
        uint16_t cur_page = api_current_page();
        const struct fxp_ui_page_def *pdef = find_page(rt, cur_page);
        uint16_t page_bg = (pdef && pdef->bg_rgb565) ? pdef->bg_rgb565 : FXP_COL_BG;
        if (do_full)
            fxp_gfx_fill_rect(&surf, 0, 0, FXP_SCREEN_W, FXP_SCREEN_H, page_bg);

        if (!(pdef && (pdef->flags & FXP_PAGE_FLAG_HIDE_TOPBAR)) &&
            (do_full || cur_topbar || carry_topbar ||
             (cur_valid && cur_dirty.y < FXP_TOPBAR_H) ||
             (has_carry && carry_dirty->y < FXP_TOPBAR_H))) {
            draw_topbar(rt, &surf);
        }

        resolve_ui_rects(rt, cur_page);
        for (uint16_t i = 0u; i < rt->ui_hdr->widget_count && i < FXP_HOST_MAX_WIDGETS; ++i) {
            if (rt->ui_widgets[i].page_id != cur_page)
                continue;
            if (!do_full && rt->ui_widgets[i].type == FXP_W_PANEL)
                continue;
            int hit_cur = (!do_full && cur_valid && rects_intersect(rt->resolved_rects[i], cur_dirty));
            int hit_carry = (!do_full && has_carry && rects_intersect(rt->resolved_rects[i], *carry_dirty));
            if (do_full || hit_cur || hit_carry) {
                const struct fxp_rect *clip = NULL;
                if (!do_full && !(hit_cur && hit_carry))
                    clip = hit_cur ? &cur_dirty : carry_dirty;
                draw_widget(rt, &surf, &rt->ui_widgets[i], rt->resolved_rects[i], clip);
            }
        }

        if (!(pdef && (pdef->flags & FXP_PAGE_FLAG_HIDE_SOFTBAR)) &&
            (do_full ||
             (cur_valid && (cur_dirty.y + cur_dirty.h) > FXP_SOFTBAR_Y) ||
             (has_carry && (carry_dirty->y + carry_dirty->h) > FXP_SOFTBAR_Y))) {
            fxp_gfx_fill_rect(&surf, 0, FXP_SOFTBAR_Y, FXP_SCREEN_W, FXP_SOFTBAR_H, FXP_COL_TOPBAR);
            fxp_gfx_hline(&surf, 0, FXP_SOFTBAR_Y, FXP_SCREEN_W, FXP_COL_BORDER);
            for (uint8_t sl = 0u; sl < 6u; ++sl) {
                const struct fxp_ui_softkey_def *sk = softkey_for_slot(rt, cur_page, sl);
                const struct fxp_softkey_override *ov = NULL;
                for (unsigned k = 0u; k < 16u; ++k) {
                    if (rt->softkey_ov[k].active && rt->softkey_ov[k].page_id == cur_page && rt->softkey_ov[k].slot == sl) {
                        ov = &rt->softkey_ov[k];
                        break;
                    }
                }
                if (ov) {
                    int active = sk && sk->state_id && sk->state_id < FXP_HOST_MAX_STATES &&
                                 rt->int_states[sk->state_id] != 0;
                    draw_softkey_btn(&surf, sl, ov->label, ov->style, active);
                } else if (sk) {
                    int active = sk->state_id && sk->state_id < FXP_HOST_MAX_STATES &&
                                 rt->int_states[sk->state_id] != 0;
                    draw_softkey_btn(&surf, sl, sk->label, sk->style, active);
                }
            }
        }
    }

    if (rt->modal_type != FXP_MODAL_NONE)
        draw_modals(rt, &surf);

    if (toast_active) {
        int tw = (int)fxp_strnlen(rt->toast_msg, sizeof(rt->toast_msg)) * 8 + 32;
        int tx = (FXP_SCREEN_W - tw) / 2;
        fxp_gfx_fill_rect(&surf, tx, FXP_SOFTBAR_Y - 38, tw, 28, FXP_COL_PANEL_ALT);
        fxp_gfx_rect(&surf, tx, FXP_SOFTBAR_Y - 38, tw, 28, FXP_COL_FOCUS);
        fxp_gfx_text(&surf, tx + 16, FXP_SOFTBAR_Y - 31, rt->toast_msg, 14u,
                     FXP_COL_TEXT, FXP_COL_PANEL_ALT, FXP_GFX_TRANSPARENT);
    }

    if (out_cur_dirty)  *out_cur_dirty = cur_dirty;
    if (out_cur_valid)  *out_cur_valid = (uint8_t)cur_valid;
    if (out_cur_topbar) *out_cur_topbar = (uint8_t)cur_topbar;
    if (out_req_full)   *out_req_full = (uint8_t)req_full;
    rt->dirty_ui = 0u;
    rt->dirty_full = 0u;
    rt->dirty_valid = 0u;
    rt->dirty_topbar = 0u;
    return 1;
}

int fxp_host_render_dirty(struct fxp_host_runtime *rt, uint16_t *frame_rgb565,
                          unsigned stride_px, struct fxp_rect *out_dirty)
{
    return fxp_host_render_dirty_ex(rt, frame_rgb565, stride_px, 0, NULL, 0,
                                    out_dirty, NULL, NULL, NULL);
}

void fxp_host_render(struct fxp_host_runtime *rt, uint16_t *frame_rgb565, unsigned stride_px)
{
    if (!rt)
        return;
    mark_dirty_full(rt);
    fxp_host_render_dirty(rt, frame_rgb565, stride_px, NULL);
}
