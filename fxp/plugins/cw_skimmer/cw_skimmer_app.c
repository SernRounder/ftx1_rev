#include "cw_app.h"

const struct fxp_v2_ctx *K = NULL;
struct cw_app *S = NULL;

static const uint8_t TX_WPM_PRESETS[6] = { 12u, 15u, 18u, 20u, 24u, 28u };

static const struct {
    uint8_t     ss_code;
    uint32_t    span_hz;
    const char *lbl;
} RF_SPANS[CW_RF_SPAN_COUNT] = {
    { 2u,   5000u, "5k"   },
    { 3u,  10000u, "10k"  },
    { 4u,  20000u, "20k"  },
    { 5u,  50000u, "50k"  },
    { 6u, 100000u, "100k" },
};

static const uint16_t CW_SH_TABLE[22] = {
    500u, 50u, 100u, 150u, 200u, 250u, 300u, 350u, 400u, 450u, 500u,
    600u, 800u, 1200u, 1400u, 1700u, 2000u, 2400u, 3000u, 3200u, 3500u, 4000u
};

#define M_ENC(len, pat) ((uint16_t)(((len) << 8) | (pat)))
static const struct {
    char     ch;
    uint16_t code;
} MORSE_U16[] = {
    {'A', M_ENC(2, 2)},  {'B', M_ENC(4, 1)},  {'C', M_ENC(4, 5)},  {'D', M_ENC(3, 1)},
    {'E', M_ENC(1, 0)},  {'F', M_ENC(4, 4)},  {'G', M_ENC(3, 3)},  {'H', M_ENC(4, 0)},
    {'I', M_ENC(2, 0)},  {'J', M_ENC(4, 14)}, {'K', M_ENC(3, 5)},  {'L', M_ENC(4, 2)},
    {'M', M_ENC(2, 3)},  {'N', M_ENC(2, 1)},  {'O', M_ENC(3, 7)},  {'P', M_ENC(4, 6)},
    {'Q', M_ENC(4, 11)}, {'R', M_ENC(3, 2)},  {'S', M_ENC(3, 0)},  {'T', M_ENC(1, 1)},
    {'U', M_ENC(3, 4)},  {'V', M_ENC(4, 8)},  {'W', M_ENC(3, 6)},  {'X', M_ENC(4, 9)},
    {'Y', M_ENC(4, 13)}, {'Z', M_ENC(4, 3)},  {'0', M_ENC(5, 31)}, {'1', M_ENC(5, 30)},
    {'2', M_ENC(5, 28)}, {'3', M_ENC(5, 24)}, {'4', M_ENC(5, 16)}, {'5', M_ENC(5, 0)},
    {'6', M_ENC(5, 1)},  {'7', M_ENC(5, 3)},  {'8', M_ENC(5, 7)},  {'9', M_ENC(5, 15)},
    {'/', M_ENC(5, 9)},  {'?', M_ENC(6, 12)}, {'.', M_ENC(6, 42)}, {',', M_ENC(6, 51)},
    {'-', M_ENC(6, 33)}, {'+', M_ENC(5, 10)}, {'=', M_ENC(5, 17)}, {'@', M_ENC(6, 22)},
};

#ifdef CW_SIM_TEST
enum { CW_SIM_TX_CAP = 131072u };
static int16_t  g_sim_tx_pcm[CW_SIM_TX_CAP];
static size_t   g_sim_tx_count = 0u;
static char     g_sim_hw_cw_text[TX_MAX_CHARS + 1];
static uint8_t  g_sim_hw_cw_wpm = 0u;
static uint32_t g_sim_hw_send_count = 0u;
static uint32_t g_sim_hw_abort_count = 0u;
#endif

struct cw_cfg_blob {
    uint32_t         magic;
    uint16_t         schema_ver;
    uint16_t         payload_sz;
    uint32_t         crc32;
    struct cw_config cfg;
};

static uint32_t crc32_calc(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0u; i < len; ++i) {
        c ^= p[i];
        for (int b = 0; b < 8; ++b)
            c = (c & 1u) ? ((c >> 1) ^ 0xEDB88320u) : (c >> 1);
    }
    return ~c;
}

static void init_default_cfg(struct cw_config *c)
{
    fxp_rt_memset(c, 0, sizeof(*c));
    c->magic = CW_APP_MAGIC;
    c->tx_tone_hz = 700u;
    c->tx_wpm_idx = 3u; /* 20 WPM */
    c->tx_follow_ch = 0u;
    c->gain_mode = 0u;
    c->view_mode = CW_VIEW_DUAL;
    c->rf_span_idx = 1u; /* 10 kHz */
    c->rf_snap = 1u;
}

static __attribute__((noinline)) int cw_cfg_load(struct cw_config *cfg)
{
    if (!K || !cfg)
        return -1;
    fxp_file_t *f = K->fs.fopen(CW_CFG_PATH, "rb");
    if (!f)
        return -1;
    struct cw_cfg_blob blob;
    size_t got = K->fs.fread(&blob, sizeof(blob), f);
    K->fs.fclose(f);
    if (got != sizeof(blob))
        return -1;
    if (blob.magic != CW_APP_MAGIC || blob.schema_ver != CW_CFG_SCHEMA_VER ||
        blob.payload_sz != sizeof(struct cw_config))
        return -1;
    if (crc32_calc(&blob.cfg, sizeof(blob.cfg)) != blob.crc32)
        return -1;
    *cfg = blob.cfg;
    if (cfg->tx_tone_hz < 300u || cfg->tx_tone_hz > 2700u)
        cfg->tx_tone_hz = 700u;
    if (cfg->tx_wpm_idx >= 6u)
        cfg->tx_wpm_idx = 3u;
    cfg->gain_mode &= 3u;
    if (cfg->view_mode >= CW_VIEW_COUNT)
        cfg->view_mode = CW_VIEW_DUAL;
    if (cfg->rf_span_idx >= CW_RF_SPAN_COUNT)
        cfg->rf_span_idx = 1u;
    cfg->rf_snap = cfg->rf_snap ? 1u : 0u;
    cfg->tx_text[TX_MAX_CHARS] = '\0';
    return 0;
}

static __attribute__((noinline)) int cw_cfg_save(const struct cw_config *cfg)
{
    if (!K || !cfg)
        return -1;
    K->fs.mkdir("I:\\FTX-1\\PLUGINS");
    K->fs.mkdir("I:\\FTX-1\\PLUGINS\\DATA");
    K->fs.mkdir(CW_DATA_DIR);

    struct cw_cfg_blob blob;
    blob.magic = CW_APP_MAGIC;
    blob.schema_ver = CW_CFG_SCHEMA_VER;
    blob.payload_sz = (uint16_t)sizeof(struct cw_config);
    blob.cfg = *cfg;
    blob.crc32 = crc32_calc(&blob.cfg, sizeof(blob.cfg));

    fxp_file_t *f = K->fs.fopen(CW_CFG_TMP_PATH, "wb");
    if (f) {
        size_t wr = K->fs.fwrite(&blob, sizeof(blob), f);
        int cl = K->fs.fclose(f);
        if (wr == sizeof(blob) && cl == 0 && K->fs.rename(CW_CFG_TMP_PATH, CW_CFG_PATH) == 0)
            return 0;
    }
    f = K->fs.fopen(CW_CFG_PATH, "wb");
    if (!f)
        return -1;
    size_t wr = K->fs.fwrite(&blob, sizeof(blob), f);
    int cl = K->fs.fclose(f);
    return (wr == sizeof(blob) && cl == 0) ? 0 : -1;
}

static void *cw_mem_alloc_fast(size_t bytes, size_t align)
{
    if (!S)
        return NULL;
    void *p = NULL;
    if (S->has_fast_pool)
        p = fxp_tlsf_alloc(&S->fast_pool, bytes, align);
    if (!p)
        p = fxp_tlsf_alloc(&S->bulk_pool, bytes, align);
    return p;
}

static void *cw_mem_alloc_bulk(size_t bytes, size_t align)
{
    if (!S)
        return NULL;
    void *p = fxp_tlsf_alloc(&S->bulk_pool, bytes, align);
    if (!p && S->has_fast_pool)
        p = fxp_tlsf_alloc(&S->fast_pool, bytes, align);
    return p;
}

static __attribute__((noinline)) int init_memory_pools(const struct fxp_v2_ctx *k, struct cw_app **out_app)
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
            if ((int)i != fast_idx) {
                bulk_idx = (int)i;
                break;
            }
        }
    }
    if (bulk_idx < 0 && fast_idx >= 0) {
        bulk_idx = fast_idx;
        fast_idx = -1;
    }
    if (bulk_idx < 0)
        return -1;

    /* Pool headers are 616 B each: keep both off the stack (1 KiB frame cap). */
    static struct fxp_tlsf_pool bpool;
    static struct fxp_tlsf_pool fpool;
    if (fxp_tlsf_init(&bpool, k->mem[bulk_idx].base, k->mem[bulk_idx].bytes) != 0)
        return -1;
    for (size_t i = 0u; i < k->mem_count; ++i) {
        if ((int)i != bulk_idx && (int)i != fast_idx)
            fxp_tlsf_add_region(&bpool, k->mem[i].base, k->mem[i].bytes);
    }

    uint8_t has_fast = 0u;
    struct cw_app *app = NULL;
    if (fast_idx >= 0 && fxp_tlsf_init(&fpool, k->mem[fast_idx].base, k->mem[fast_idx].bytes) == 0) {
        has_fast = 1u;
        app = (struct cw_app *)fxp_tlsf_alloc(&fpool, sizeof(*app), 16u);
    }
    if (!app)
        app = (struct cw_app *)fxp_tlsf_alloc(&bpool, sizeof(*app), 16u);
    if (!app)
        return -1;

    fxp_rt_memset(app, 0, sizeof(*app));
    app->k = k;
    app->bulk_pool = bpool;
    if (has_fast) {
        app->fast_pool = fpool;
        app->has_fast_pool = 1u;
    }
    *out_app = app;
    return 0;
}

uint16_t cw_morse_code_of(char c)
{
    if (c >= 'a' && c <= 'z')
        c = (char)(c - ('a' - 'A'));
    for (size_t i = 0u; i < sizeof(MORSE_U16) / sizeof(MORSE_U16[0]); ++i) {
        if (MORSE_U16[i].ch == c)
            return MORSE_U16[i].code;
    }
    return 0u;
}

void cw_sanitize_text(char *dst, const char *src, size_t cap)
{
    if (!dst || !cap)
        return;
    size_t out = 0u;
    int prev_sp = 1;
    for (size_t i = 0u; src && src[i] && out + 1u < cap; ++i) {
        char c = src[i];
        if (c >= 'a' && c <= 'z')
            c = (char)(c - ('a' - 'A'));
        if (c == ' ') {
            if (!prev_sp) {
                dst[out++] = ' ';
                prev_sp = 1;
            }
        } else if (cw_morse_code_of(c)) {
            dst[out++] = c;
            prev_sp = 0;
        }
    }
    if (out && dst[out - 1u] == ' ')
        --out;
    dst[out] = '\0';
}

uint16_t cw_app_current_tx_hz(void)
{
    if (!S)
        return 700u;
    if (S->cfg.tx_follow_ch && S->slots[S->selected_slot].active &&
        S->slots[S->selected_slot].hz >= 150u && S->slots[S->selected_slot].hz <= 2900u)
        return S->slots[S->selected_slot].hz;
    uint16_t hz = S->cfg.tx_tone_hz;
    if (hz < 300u) hz = 300u;
    if (hz > 2700u) hz = 2700u;
    return hz;
}

uint32_t cw_app_current_tx_wpm(void)
{
    if (!S)
        return 20u;
    return TX_WPM_PRESETS[S->cfg.tx_wpm_idx % 6u];
}

uint32_t cw_app_rf_span_hz(uint8_t span_idx)
{
    if (span_idx >= CW_RF_SPAN_COUNT)
        span_idx = 1u;
    return RF_SPANS[span_idx].span_hz;
}

const char *cw_app_rf_span_label(uint8_t span_idx)
{
    if (span_idx >= CW_RF_SPAN_COUNT)
        span_idx = 1u;
    return RF_SPANS[span_idx].lbl;
}

static void cw_rf_clear_locked(void)
{
    if (S->rf_wf_ring)
        fxp_rt_memset(S->rf_wf_ring, 0, (size_t)RF_WF_W * WF_H);
    fxp_rt_memset(S->rf_spec_live, 0, sizeof(S->rf_spec_live));
    S->rf_wf_head = 0u;
}

static void cw_rf_shift_vfo_locked(uint64_t new_vfo_hz)
{
    if (!S->rf_wf_ring || !S->rf_last_vfo_hz || new_vfo_hz == S->rf_last_vfo_hz) {
        S->rf_last_vfo_hz = new_vfo_hz;
        return;
    }
    int64_t df = (int64_t)new_vfo_hz - (int64_t)S->rf_last_vfo_hz;
    uint32_t span = cw_app_rf_span_hz(S->rf_span_idx);
    S->rf_last_vfo_hz = new_vfo_hz;
    if (df >= (int64_t)(span / 2u) || df <= -(int64_t)(span / 2u)) {
        cw_rf_clear_locked();
        return;
    }
    int64_t num = df * (int64_t)(WF_H - 1);
    int dy = (int)((num >= 0 ? (num + (int64_t)span / 2) : (num - (int64_t)span / 2)) / (int64_t)span);
    if (dy == 0)
        return;
    if (dy >= WF_H || dy <= -WF_H) {
        cw_rf_clear_locked();
        return;
    }
    for (int col = 0; col < RF_WF_W; ++col) {
        uint8_t *c = S->rf_wf_ring + (size_t)col * WF_H;
        if (dy > 0) {
            for (int r = WF_H - 1; r >= dy; --r)
                c[r] = c[r - dy];
            for (int r = 0; r < dy; ++r)
                c[r] = 0u;
        } else {
            int s = -dy;
            for (int r = 0; r < WF_H - s; ++r)
                c[r] = c[r + s];
            for (int r = WF_H - s; r < WF_H; ++r)
                c[r] = 0u;
        }
    }
    if (dy > 0) {
        for (int r = WF_H - 1; r >= dy; --r)
            S->rf_spec_live[r] = S->rf_spec_live[r - dy];
        for (int r = 0; r < dy; ++r)
            S->rf_spec_live[r] = 0u;
    } else {
        int s = -dy;
        for (int r = 0; r < WF_H - s; ++r)
            S->rf_spec_live[r] = S->rf_spec_live[r + s];
        for (int r = WF_H - s; r < WF_H; ++r)
            S->rf_spec_live[r] = 0u;
    }
}

static void cw_send_scope_span_cat(uint8_t span_idx)
{
    if (!K || span_idx >= CW_RF_SPAN_COUNT)
        return;
    char cmd[12];
    cmd[0] = 'S'; cmd[1] = 'S'; cmd[2] = '0'; cmd[3] = '5';
    cmd[4] = (char)('0' + RF_SPANS[span_idx].ss_code);
    cmd[5] = '0'; cmd[6] = '0'; cmd[7] = '0'; cmd[8] = '0';
    cmd[9] = ';'; cmd[10] = '\0';
    K->radio.cat_cmd(cmd, NULL, 0u, 0u);
}

static void cw_send_scope_center_cat(void)
{
    if (!K)
        return;
    /* SS0640000; => W/F CENTER (NORMAL) so current VFO stays centered */
    K->radio.cat_cmd("SS0640000;", NULL, 0u, 0u);
}

void cw_app_set_view_mode(uint8_t mode)
{
    if (!S)
        return;
    if (!S->has_scope || mode >= CW_VIEW_COUNT)
        mode = CW_VIEW_DUAL;
    if (S->view_mode == mode)
        return;
    S->view_mode = mode;
    S->cfg.view_mode = mode;
    if (S->has_scope) {
        cw_send_scope_center_cat();
        cw_send_scope_span_cat(S->rf_span_idx);
    }
    S->ui_dirty = 1u;
}

void cw_app_cycle_view_mode(void)
{
    if (!S)
        return;
    if (!S->has_scope) {
        cw_app_toast("AF ONLY (NO SCOPE)", 1000u);
        return;
    }
    uint8_t next = (uint8_t)((S->view_mode + 1u) % CW_VIEW_COUNT);
    cw_app_set_view_mode(next);
    static const char *const VN[CW_VIEW_COUNT] = { "VIEW: DUAL RF+AF", "VIEW: RF SCOPE" };
    cw_app_toast(VN[next], 1000u);
}

void cw_app_set_rf_span_idx(uint8_t idx, int show_toast)
{
    if (!S)
        return;
    if (idx >= CW_RF_SPAN_COUNT)
        idx = (uint8_t)(CW_RF_SPAN_COUNT - 1u);
    S->rf_span_idx = idx;
    S->cfg.rf_span_idx = idx;
    if (S->state_sem > 0)
        K->rtos.sem_wait(S->state_sem, FXP_WAIT_FOREVER);
    cw_rf_clear_locked();
    if (S->state_sem > 0)
        K->rtos.sem_signal(S->state_sem);
    cw_send_scope_span_cat(idx);
    if (show_toast) {
        char msg[28];
        fxp_rt_snprintf(msg, sizeof(msg), "RF SPAN %sHz", RF_SPANS[idx].lbl);
        cw_app_toast(msg, 1000u);
    }
    S->ui_dirty = 1u;
}

void cw_app_toggle_rf_snap(void)
{
    if (!S)
        return;
    S->rf_snap = S->rf_snap ? 0u : 1u;
    S->cfg.rf_snap = S->rf_snap;
    cw_app_toast(S->rf_snap ? "PEAK SNAP ON" : "PEAK SNAP OFF", 900u);
    S->ui_dirty = 1u;
}

void cw_app_rf_qsy_at_row(int row)
{
    if (!K || !S || __atomic_load_n(&S->tx_state, __ATOMIC_ACQUIRE) != CW_TX_IDLE)
        return;
    if (row < 0) row = 0;
    if (row >= WF_H) row = WF_H - 1;

    if (S->rf_snap) {
        if (S->state_sem > 0)
            K->rtos.sem_wait(S->state_sem, FXP_WAIT_FOREVER);
        int lo = row - 6;
        int hi = row + 6;
        if (lo < 0) lo = 0;
        if (hi >= WF_H) hi = WF_H - 1;
        int best_r = row;
        uint8_t best_v = S->rf_spec_live[row];
        uint8_t min_v = best_v;
        for (int r = lo; r <= hi; ++r) {
            uint8_t v = S->rf_spec_live[r];
            if (v > best_v) {
                best_v = v;
                best_r = r;
            }
            if (v < min_v)
                min_v = v;
        }
        if (S->state_sem > 0)
            K->rtos.sem_signal(S->state_sem);
        if ((int)best_v >= (int)min_v + 24)
            row = best_r;
    }

    uint32_t span = cw_app_rf_span_hz(S->rf_span_idx);
    int64_t df = ((int64_t)(WF_H - 1 - 2 * row) * (int64_t)span) / (2 * (WF_H - 1));

    struct fxp_radio_state rs;
    K->radio.get_state(&rs);
    uint64_t cur = rs.active_vfo ? rs.vfo_b_hz : rs.vfo_a_hz;
    int64_t pitch = (int64_t)(rs.cw_pitch_hz ? rs.cw_pitch_hz : 700u);
    int64_t target = (int64_t)cur + df;
    if (rs.mode == FXP_MODE_USB || rs.mode == FXP_MODE_DATA_U)
        target -= pitch;
    else if (rs.mode == FXP_MODE_LSB || rs.mode == FXP_MODE_DATA_L)
        target += pitch;

    int64_t step = (span <= 10000u) ? 10 : (span <= 50000u ? 50 : 100);
    target = ((target + step / 2) / step) * step;
    if (target < 30000ll)
        target = 30000ll;

    if (fxp_cat_set_freq_hz(K, rs.active_vfo, (uint64_t)target) == 0) {
        S->last_vfo_hz = (uint64_t)target;
        if (S->state_sem > 0)
            K->rtos.sem_wait(S->state_sem, FXP_WAIT_FOREVER);
        cw_rf_shift_vfo_locked((uint64_t)target);
        if (S->state_sem > 0)
            K->rtos.sem_signal(S->state_sem);
        cw_app_request_discontinuity();
        uint32_t mhz = (uint32_t)((uint64_t)target / 1000000ull);
        uint32_t khz = (uint32_t)(((uint64_t)target / 1000ull) % 1000ull);
        uint32_t hz10 = (uint32_t)(((uint64_t)target % 1000ull) / 10ull);
        char msg[28];
        fxp_rt_snprintf(msg, sizeof(msg), "QSY %u.%03u.%02u", (unsigned)mhz, (unsigned)khz, (unsigned)hz10);
        cw_app_toast(msg, 1200u);
    }
}

void cw_app_set_macro_cq(void)
{
    if (!K || !S)
        return;
    struct fxp_radio_state rs;
    K->radio.get_state(&rs);
    char raw[TX_MAX_CHARS + 1];
    const char *call = rs.my_call[0] ? rs.my_call : "FTX1";
    fxp_rt_snprintf(raw, sizeof(raw), "CQ CQ DE %s K", call);
    cw_sanitize_text(S->cfg.tx_text, raw, sizeof(S->cfg.tx_text));
    S->ui_dirty = 1u;
}

void cw_app_toast(const char *msg, uint32_t duration_ms)
{
    if (!K || !S || !msg)
        return;
    fxp_rt_strlcpy(S->toast_msg, msg, sizeof(S->toast_msg));
    S->toast_until_ms = K->time.now_ms() + duration_ms;
    S->ui_dirty = 1u;
}

void cw_app_request_discontinuity(void)
{
    if (!S)
        return;
    __atomic_store_n(&S->reset_req, 1u, __ATOMIC_RELEASE);
    if (S->dec_flg > 0)
        K->rtos.flg_set(S->dec_flg, CW_DEC_FLG_RESET);
}

void cw_app_request_preferred_hz(uint16_t hz)
{
    if (!S)
        return;
    __atomic_store_n(&S->pref_hz_req, hz, __ATOMIC_RELEASE);
    __atomic_store_n(&S->pref_hz_dirty, 1u, __ATOMIC_RELEASE);
    if (S->dec_flg > 0)
        K->rtos.flg_set(S->dec_flg, CW_DEC_FLG_DATA);
}

static inline uint32_t sym_len_at(uint16_t code, unsigned idx, uint32_t unit)
{
    return ((code >> idx) & 1u) ? (3u * unit) : unit;
}

static uint32_t compute_tx_total_samples(const char *msg, uint32_t unit)
{
    uint32_t total = 1600u; /* 50ms lead + 50ms tail */
    size_t len = fxp_rt_strlen(msg);
    for (size_t i = 0u; i < len; ++i) {
        uint16_t code = cw_morse_code_of(msg[i]);
        unsigned mlen = code >> 8;
        if (!mlen)
            continue;
        for (unsigned k = 0u; k < mlen; ++k)
            total += sym_len_at(code, k, unit) + (k + 1u < mlen ? unit : 0u);
        if (i + 1u < len) {
            if (msg[i + 1u] == ' ') {
                total += 7u * unit;
                ++i;
            } else {
                total += 3u * unit;
            }
        }
    }
    return total;
}

static int advance_tx_segment(void)
{
    const uint32_t unit = 19200u / cw_app_current_tx_wpm();
    uint16_t code;
    unsigned mlen;
    if (S->tx_seg == TX_SEG_LEAD) {
        S->tx_char_idx = 0u;
        S->tx_pat_idx = 0u;
    } else if (S->tx_seg == TX_SEG_MARK) {
        code = cw_morse_code_of(S->tx_send_buf[S->tx_char_idx]);
        mlen = code >> 8;
        if (S->tx_pat_idx + 1u < mlen) {
            ++S->tx_pat_idx;
            S->tx_seg = TX_SEG_INTRA;
            S->tx_el_len = unit;
            return 0;
        }
        if ((uint32_t)S->tx_char_idx + 1u < S->tx_total_chars) {
            int sp = (S->tx_send_buf[S->tx_char_idx + 1u] == ' ');
            S->tx_seg = sp ? TX_SEG_WORD : TX_SEG_CHAR;
            S->tx_el_len = (sp ? 7u : 3u) * unit;
        } else {
            S->tx_char_idx = S->tx_total_chars;
            S->tx_seg = TX_SEG_TAIL;
            S->tx_el_len = 800u;
            S->ui_dirty = 1u;
        }
        return 0;
    } else if (S->tx_seg == TX_SEG_INTRA) {
        code = cw_morse_code_of(S->tx_send_buf[S->tx_char_idx]);
        if (!(code >> 8))
            return 1;
        S->tx_seg = TX_SEG_MARK;
        S->tx_el_len = sym_len_at(code, S->tx_pat_idx, unit);
        return 0;
    } else if (S->tx_seg == TX_SEG_CHAR || S->tx_seg == TX_SEG_WORD) {
        S->tx_char_idx = (uint8_t)(S->tx_char_idx + (S->tx_seg == TX_SEG_WORD ? 2u : 1u));
        S->tx_pat_idx = 0u;
    } else {
        return 1;
    }

    while (S->tx_char_idx < S->tx_total_chars && S->tx_send_buf[S->tx_char_idx] == ' ')
        ++S->tx_char_idx;
    if (S->tx_char_idx >= S->tx_total_chars) {
        S->tx_seg = TX_SEG_TAIL;
        S->tx_el_len = 800u;
        S->ui_dirty = 1u;
        return 0;
    }
    code = cw_morse_code_of(S->tx_send_buf[S->tx_char_idx]);
    if (!(code >> 8))
        return 1;
    S->tx_seg = TX_SEG_MARK;
    S->tx_el_len = sym_len_at(code, 0u, unit);
    S->ui_dirty = 1u;
    return 0;
}

static size_t cw_tx_gen_pcm(int16_t *pcm_out, size_t max_samples)
{
    if (!K || !S || !pcm_out || S->tx_stream_done)
        return 0u;
    const float two_pi = 6.283185307f;
    const float pi_f = 3.141592654f;
    const float dphi = (two_pi * (float)S->tx_active_hz) / 16000.0f;
    size_t n = 0u;
    while (n < max_samples) {
        if (S->tx_el_pos >= S->tx_el_len) {
            S->tx_el_pos = 0u;
            if (advance_tx_segment()) {
                __atomic_store_n(&S->tx_stream_done, 1u, __ATOMIC_RELEASE);
                break;
            }
        }
        int16_t sv = 0;
        if (S->tx_seg == TX_SEG_MARK) {
            float env = 1.0f;
            uint32_t rem = (S->tx_el_len - 1u) - S->tx_el_pos;
            uint32_t edge = (S->tx_el_pos < 80u) ? S->tx_el_pos : (rem < 80u ? rem : 80u);
            if (edge < 80u)
                env = 0.5f * (1.0f - K->dsp.fast_cosf(pi_f * (float)edge * (1.0f / 80.0f)));
            sv = (int16_t)(14000.0f * env * K->dsp.fast_sinf(S->tx_phase_rad));
            S->tx_phase_rad += dphi;
            if (S->tx_phase_rad >= two_pi)
                S->tx_phase_rad -= two_pi;
        } else {
            S->tx_phase_rad = 0.0f;
        }
        pcm_out[n++] = sv;
        ++S->tx_el_pos;
        S->tx_done_samples = S->tx_done_samples + 1u;
    }
    return n;
}

static void finish_tx_cleanup(const char *msg)
{
    __atomic_store_n(&S->tx_state, CW_TX_IDLE, __ATOMIC_RELEASE);
    __atomic_store_n(&S->tx_stream_done, 0u, __ATOMIC_RELEASE);
    S->ui_dirty = 1u;
    if (msg)
        cw_app_toast(msg, 1200u);
}

void cw_app_abort_tx(int show_toast)
{
    if (!K || !S)
        return;
    uint8_t st = __atomic_load_n(&S->tx_state, __ATOMIC_ACQUIRE);
    if (st == CW_TX_IDLE)
        return;
    if (st == CW_TX_HW_CW) {
        K->radio.cw_abort();
#ifdef CW_SIM_TEST
        g_sim_hw_abort_count++;
#endif
    } else {
        K->audio.tx_abort();
    }
    finish_tx_cleanup(show_toast ? "CW TX ABORTED" : NULL);
}

void cw_app_handle_send(void)
{
    if (!K || !S)
        return;
    if (__atomic_load_n(&S->tx_state, __ATOMIC_ACQUIRE) != CW_TX_IDLE) {
        cw_app_abort_tx(1);
        return;
    }
    cw_sanitize_text(S->tx_send_buf, S->cfg.tx_text, sizeof(S->tx_send_buf));
    if (!S->tx_send_buf[0]) {
        cw_app_toast("ENTER CW MESSAGE", 1200u);
        return;
    }

    struct fxp_radio_state rs;
    K->radio.get_state(&rs);
    if (rs.tx_inhibited) {
        cw_app_toast("TX INHIBITED", 1200u);
        return;
    }

    S->tx_total_chars = (uint8_t)fxp_rt_strlen(S->tx_send_buf);
    S->tx_active_hz = cw_app_current_tx_hz();
    uint32_t wpm = cw_app_current_tx_wpm();
    uint32_t total = compute_tx_total_samples(S->tx_send_buf, 19200u / wpm);
    uint32_t now = K->time.now_ms();
    S->tx_start_ms = now;
    S->last_tx_draw_ms = now;
    S->tx_char_idx = 0u;
    S->tx_done_samples = 0u;
    S->tx_total_samples = total;

    if (rs.mode == FXP_MODE_CW_U || rs.mode == FXP_MODE_CW_L) {
        if (fxp_cat_cw_send_text(K, S->tx_send_buf, (uint8_t)wpm) != 0) {
            cw_app_toast("CW BUSY", 1200u);
            return;
        }
#ifdef CW_SIM_TEST
        fxp_rt_strlcpy(g_sim_hw_cw_text, S->tx_send_buf, sizeof(g_sim_hw_cw_text));
        g_sim_hw_cw_wpm = (uint8_t)wpm;
        g_sim_hw_send_count++;
#endif
        S->hw_cw_ever_used = 1u;
        S->tx_wait_until_ms = now + (total >> 4) + 350u;
        S->focus_id = CW_FOC_SK_SEND;
        __atomic_store_n(&S->tx_state, CW_TX_HW_CW, __ATOMIC_RELEASE);
        cw_app_toast("HW CW TX", 1000u);
        return;
    }

    if ((rs.mode != FXP_MODE_DATA_U && rs.mode != FXP_MODE_USB &&
         rs.mode != FXP_MODE_DATA_L && rs.mode != FXP_MODE_LSB) ||
        !K->audio.tx_available()) {
        cw_app_toast("TX UNAVAIL", 1200u);
        return;
    }

    S->tx_phase_rad = 0.0f;
    S->tx_seg = TX_SEG_LEAD;
    S->tx_el_pos = 0u;
    S->tx_el_len = 800u;
    __atomic_store_n(&S->tx_stream_done, 0u, __ATOMIC_RELEASE);

#ifdef CW_SIM_TEST
    g_sim_tx_count = 0u;
#endif

    struct fxp_tx_params params;
    fxp_rt_memset(&params, 0, sizeof(params));
    params.ptt_lead_ms = 30u;
    params.hang_ms = 250u;
    params.max_lease_ms = 60000u;
    params.max_swr_x100 = 300u;

    if (K->audio.tx_start(&params, S->aud_flg, CW_AUD_FLG_TX) != 0) {
        cw_app_toast("TX DENIED", 1200u);
        return;
    }
    S->focus_id = CW_FOC_SK_SEND;
    __atomic_store_n(&S->tx_state, CW_TX_STREAM, __ATOMIC_RELEASE);
    if (S->aud_flg > 0)
        K->rtos.flg_set(S->aud_flg, CW_AUD_FLG_TX);
    cw_app_toast("CW AUDIO TX", 1000u);
}

static void cw_app_service_tx(uint32_t now_ms)
{
    uint8_t st = __atomic_load_n(&S->tx_state, __ATOMIC_ACQUIRE);
    if (st == CW_TX_IDLE)
        return;

    if (st == CW_TX_HW_CW) {
        uint32_t est = S->tx_total_samples >> 4;
        uint32_t el = now_ms - S->tx_start_ms;
        if (est && S->tx_total_chars) {
            uint32_t ch = (el * S->tx_total_chars) / est;
            S->tx_char_idx = (uint8_t)(ch > S->tx_total_chars ? S->tx_total_chars : ch);
            S->tx_done_samples = el < est ? (el << 4) : S->tx_total_samples;
        }
        if ((int32_t)(now_ms - S->tx_wait_until_ms) >= 0) {
            /* Explicitly clear MAIN tx->cw_active and DISPLAY DS->cw_tx_queued */
            K->radio.cw_abort();
#ifdef CW_SIM_TEST
            g_sim_hw_abort_count++;
#endif
            finish_tx_cleanup("CW TX DONE");
        } else if ((uint32_t)(now_ms - S->last_tx_draw_ms) >= 120u) {
            S->last_tx_draw_ms = now_ms;
            S->ui_dirty = 1u;
        }
        return;
    }

    if (st == CW_TX_STREAM || st == CW_TX_DRAINING) {
        int tst = K->audio.tx_state();
        if (tst == FXP_TX_STATE_FAULT) {
            struct fxp_radio_state rs;
            K->radio.get_state(&rs);
            K->audio.tx_abort();
            finish_tx_cleanup(rs.swr_x100 >= 300u ? "TX FAULT: SWR" : "TX FAULT");
            return;
        }
        if (st == CW_TX_DRAINING) {
            if (tst == FXP_TX_STATE_IDLE || (uint32_t)(now_ms - S->tx_start_ms) > (S->tx_total_samples >> 4) + 3000u)
                finish_tx_cleanup("CW TX DONE");
        } else {
            if (tst == FXP_TX_STATE_IDLE && (uint32_t)(now_ms - S->tx_start_ms) > 500u) {
                finish_tx_cleanup("CW TX DONE");
                return;
            }
            if ((uint32_t)(now_ms - S->last_tx_draw_ms) >= 120u) {
                S->last_tx_draw_ms = now_ms;
                S->ui_dirty = 1u;
            }
        }
    }
}

static uint16_t channel_hz(const struct cw_channel *c)
{
    uint32_t hz = ((uint32_t)c->matcher.ibin * CW_SKIMMER_FS) / CW_SKIMMER_FFT_N;
    return (uint16_t)(hz > 4000u ? 4000u : hz);
}

static uint8_t channel_wpm(const struct cw_channel *c)
{
    if (c->extractor.stats.first_batch)
        return 0u;
    const struct cw_stats *st = &c->extractor.stats;
    float den = 0.58f * cw_test_expf(st->mu[0]) +
                0.42f * cw_test_expf(st->mu[1]) +
                0.65f * cw_test_expf(st->mu[2]);
    if (den <= 0.0f)
        return 0u;
    int wpm = (int)(281.25f / den + 0.5f);
    return (wpm < 0) ? 0u : (wpm > 99 ? 99u : (uint8_t)wpm);
}

static void push_fft_to_visuals(const float *spec, int push_wf_col)
{
    float sum = 0.0f;
    int cnt = 0;
    for (int b = 26; b <= 204; b += 3) {
        if (spec[b] > 1e-6f) {
            sum += K->dsp.fast_log10f(spec[b]);
            ++cnt;
        }
    }
    static const float gain_db[4] = { 0.0f, 0.6f, 1.2f, -0.6f };
    float fl = (cnt ? sum / (float)cnt : -4.34f) + 0.282f - gain_db[S->gain_mode & 3u];
    uint8_t *col = push_wf_col ? (S->wf_ring + (size_t)S->wf_head * WF_BINS) : NULL;
    for (int b = 0; b < WF_BINS; ++b) {
        float mag = (K->dsp.fast_log10f(spec[b] > 1e-9f ? spec[b] : 1e-9f) - fl) * (1.0f / 1.824f);
        int m8 = (mag <= 0.0f) ? 0 : (mag >= 1.0f ? 255 : (int)(mag * 255.0f));
        if (col)
            col[b] = (uint8_t)m8;
        S->spec_live[b] = (uint8_t)(((int)S->spec_live[b] * 55 + m8 * 45) / 100);
    }
    if (push_wf_col)
        S->wf_head = (S->wf_head + 1u) % WF_W;
}

static void sync_slots_from_skimmer(uint32_t now_ms)
{
    struct fxp_time_sync ts;
    struct fxp_datetime dt;
    fxp_rt_memset(&ts, 0, sizeof(ts));
    fxp_rt_memset(&dt, 0, sizeof(dt));
    if (K->time.get_utc_sync(&ts) == 0 && ts.utc_us > 0ull)
        fxp_utc_us_to_datetime(&ts, &dt);

    for (int i = 0; i < MAX_SLOTS; ++i) {
        struct cw_ui_slot *sl = &S->slots[i];
        if (!sl->active)
            continue;
        int alive = 0;
        for (int k = 0; k < CW_SKIMMER_MAX_CH; ++k) {
            if (S->sk->ch[k].used && S->sk->ch[k].state != 3 && S->sk->ch[k].id == sl->ch_id) {
                alive = 1;
                break;
            }
        }
        if (!alive) {
            sl->live_key = 0u;
            if ((uint32_t)(now_ms - sl->last_update_ms) > SLOT_STALE_MS)
                sl->active = 0u;
        }
    }

    for (int k = 0; k < CW_SKIMMER_MAX_CH; ++k) {
        const struct cw_channel *c = &S->sk->ch[k];
        if (!c->used || c->state == 3 || !c->msg_count)
            continue;
        uint16_t hz = channel_hz(c);
        if (hz < 120u || hz > 3000u)
            continue;

        int slot_idx = -1, oldest = -1;
        uint32_t best_age = 0u;
        for (int i = 0; i < MAX_SLOTS; ++i) {
            if (S->slots[i].active && S->slots[i].ch_id == c->id) {
                slot_idx = i;
                break;
            }
            if (!S->slots[i].active && slot_idx < 0)
                slot_idx = i;
            if ((uint8_t)i != S->selected_slot &&
                (uint32_t)(now_ms - S->slots[i].last_update_ms) >= best_age) {
                best_age = now_ms - S->slots[i].last_update_ms;
                oldest = i;
            }
        }
        if (slot_idx < 0)
            slot_idx = oldest;
        if (slot_idx < 0)
            continue;

        struct cw_ui_slot *sl = &S->slots[slot_idx];
        if (!sl->active || sl->ch_id != c->id) {
            fxp_rt_memset(sl, 0, sizeof(*sl));
            sl->active = 1u;
            sl->ch_id = c->id;
            sl->last_drop_cols = c->msg_drop_cols;
            S->snr_px[slot_idx] = 18u;
        }
        sl->hz = hz;
        uint8_t w = channel_wpm(c);
        if (w)
            sl->wpm = w;
        sl->live_key = c->envelope.active[1] ? 1u : 0u;
        if (sl->live_key) {
            S->key_glow[slot_idx] = 255u;
            S->ui_dirty = 1u;
        }
        int pr = (int)((S->sk->peak_ratio[c->matcher.ibin] - 1.5f) * 6.75f);
        S->snr_px[slot_idx] = (uint8_t)(pr < 9 ? 9 : (pr > 54 ? 54 : pr));

        if (c->msg_drop_cols > sl->last_drop_cols) {
            uint32_t d = c->msg_drop_cols - sl->last_drop_cols;
            sl->split_pos = (d < sl->split_pos) ? (uint8_t)(sl->split_pos - d) : 0u;
            sl->last_drop_cols = c->msg_drop_cols;
        }

        char buf[TEXT_CAP];
        size_t p = 0u;
        for (int i = 0; i < (int)c->msg_count && p + 2u < sizeof(buf); ++i) {
            buf[p++] = c->msg_chars[i].ch;
            if (c->msg_chars[i].break_kind && i + 1 < (int)c->msg_count && p + 2u < sizeof(buf))
                buf[p++] = ' ';
        }
        buf[p] = '\0';

        if (fxp_rt_strcmp(buf, sl->text) != 0) {
            fxp_rt_strlcpy(sl->text, buf, sizeof(sl->text));
            sl->text_len = (uint8_t)p;
            if (sl->split_pos > sl->text_len)
                sl->split_pos = 0u;
            sl->last_update_ms = now_ms;
            sl->rtc_h = dt.hour;
            sl->rtc_m = dt.min;
            sl->rtc_s = dt.sec;
            sl->has_rtc = 1u;

            int ovf = 0;
            while ((unsigned)(sl->text_len - sl->split_pos) > LIVE_COLS) {
                sl->split_pos = (uint8_t)(sl->split_pos + 14u);
                ovf = 1;
            }
            if (ovf) {
                sl->scroll_off = (sl->split_pos > HIST_COLS) ? (uint8_t)(sl->split_pos - HIST_COLS) : 0u;
                sl->pause_until_ms = now_ms + PAUSE_ON_OVERFLOW_MS;
                sl->last_scroll_ms = sl->pause_until_ms;
            }
            S->ui_dirty = 1u;
        }
    }
}

static void pump_audio_rx_and_tx(void)
{
    for (;;) {
        size_t got = K->audio.rx_read(S->aud_rx_tmp, 1024u, NULL, NULL);
        if (got == 0u)
            break;
        if (__atomic_load_n(&S->hold, __ATOMIC_ACQUIRE) ||
            __atomic_load_n(&S->tx_state, __ATOMIC_ACQUIRE) != CW_TX_IDLE)
            continue;

        unsigned pk = 0u;
        for (size_t i = 0u; i < got; ++i) {
            int16_t s = S->aud_rx_tmp[i];
            unsigned v = (unsigned)(s < 0 ? -s : s);
            if (v > pk)
                pk = v;
        }
        S->rx_peak = (uint16_t)((S->rx_peak * 3u + (pk > 65535u ? 65535u : pk)) >> 2);
        unsigned px = (S->rx_peak * 160u) / 24000u;
        if (px > 160u)
            px = 160u;
        __atomic_store_n(&S->af_smooth_px, (uint8_t)px, __ATOMIC_RELAXED);
        if (px >= S->af_peak_px)
            S->af_peak_px = (uint8_t)px;

        uint32_t wr = __atomic_load_n(&S->rx_wr, __ATOMIC_RELAXED);
        uint32_t rd = __atomic_load_n(&S->rx_rd, __ATOMIC_ACQUIRE);
        uint32_t free_sp = CW_RX_RING_CAP - (wr - rd);
        size_t push_n = got < free_sp ? got : free_sp;
        for (size_t i = 0u; i < push_n; ++i)
            S->rx_ring[(wr + (uint32_t)i) & CW_RX_RING_MASK] = S->aud_rx_tmp[i];
        if (push_n > 0u) {
            __atomic_store_n(&S->rx_wr, wr + (uint32_t)push_n, __ATOMIC_RELEASE);
            if (S->dec_flg > 0)
                K->rtos.flg_set(S->dec_flg, CW_DEC_FLG_DATA);
        }
    }

    if (__atomic_load_n(&S->tx_state, __ATOMIC_ACQUIRE) == CW_TX_STREAM) {
        int tst = K->audio.tx_state();
        if (tst == FXP_TX_STATE_KEYED) {
            while (K->audio.tx_space() >= 256u && !__atomic_load_n(&S->tx_stream_done, __ATOMIC_ACQUIRE)) {
                size_t cap = K->audio.tx_space();
                if (cap > 512u)
                    cap = 512u;
                size_t n = cw_tx_gen_pcm(S->tx_pcm_tmp, cap);
                if (n == 0u)
                    break;
                size_t sent = K->audio.tx_write(S->tx_pcm_tmp, n);
#ifdef CW_SIM_TEST
                if (sent > 0u && g_sim_tx_count < CW_SIM_TX_CAP) {
                    size_t room = CW_SIM_TX_CAP - g_sim_tx_count;
                    size_t cpy = sent < room ? sent : room;
                    fxp_rt_memcpy(g_sim_tx_pcm + g_sim_tx_count, S->tx_pcm_tmp, cpy * sizeof(int16_t));
                    g_sim_tx_count += cpy;
                }
#endif
                if (sent < n)
                    break;
            }
            if (__atomic_load_n(&S->tx_stream_done, __ATOMIC_ACQUIRE)) {
                K->audio.tx_end();
                __atomic_store_n(&S->tx_state, CW_TX_DRAINING, __ATOMIC_RELEASE);
                S->ui_dirty = 1u;
            }
        }
    }
}

static void cw_audio_task(void *arg)
{
    (void)arg;
    while (!__atomic_load_n(&S->stop_req, __ATOMIC_ACQUIRE)) {
        uint32_t ptn = 0u;
        uint32_t to = (__atomic_load_n(&S->tx_state, __ATOMIC_ACQUIRE) == CW_TX_STREAM) ? 10u : 20u;
        K->rtos.flg_wait(S->aud_flg, CW_AUD_FLG_RX | CW_AUD_FLG_TX | CW_AUD_FLG_STOP,
                         FXP_FLG_WAIT_OR | FXP_FLG_WAIT_CLR, &ptn, to);
        if (__atomic_load_n(&S->stop_req, __ATOMIC_ACQUIRE))
            break;
        pump_audio_rx_and_tx();
    }
}

static void process_decode_step(void)
{
    if (__atomic_exchange_n(&S->reset_req, 0u, __ATOMIC_ACQ_REL)) {
        cw_skimmer_discontinuity(S->sk);
        if (S->state_sem > 0)
            K->rtos.sem_wait(S->state_sem, FXP_WAIT_FOREVER);
        fxp_rt_memset(S->slots, 0, sizeof(S->slots));
        fxp_rt_memset(S->spec_live, 0, sizeof(S->spec_live));
        if (S->state_sem > 0)
            K->rtos.sem_signal(S->state_sem);
        S->ui_dirty = 1u;
    }

    if (__atomic_exchange_n(&S->pref_hz_dirty, 0u, __ATOMIC_ACQ_REL))
        cw_skimmer_set_preferred(S->sk, __atomic_load_n(&S->pref_hz_req, __ATOMIC_ACQUIRE));

    struct fxp_radio_state rs;
    K->radio.get_state(&rs);
    uint64_t vfo = rs.active_vfo ? rs.vfo_b_hz : rs.vfo_a_hz;
    uint16_t pitch = rs.cw_pitch_hz ? rs.cw_pitch_hz : 700u;
    if (rs.mode != S->last_mode ||
        (vfo > S->last_vfo_hz ? vfo - S->last_vfo_hz : S->last_vfo_hz - vfo) > 3000ull) {
        cw_skimmer_discontinuity(S->sk);
        S->last_vfo_hz = vfo;
        S->last_mode = rs.mode;
    }
    if ((rs.mode == FXP_MODE_CW_L || rs.mode == FXP_MODE_CW_U) && pitch != S->last_pitch_hz)
        cw_skimmer_set_preferred(S->sk, pitch);
    S->last_pitch_hz = pitch;

    for (;;) {
        uint32_t rd = __atomic_load_n(&S->rx_rd, __ATOMIC_RELAXED);
        uint32_t wr = __atomic_load_n(&S->rx_wr, __ATOMIC_ACQUIRE);
        uint32_t avail = wr - rd;
        if (avail == 0u)
            break;
        size_t chunk = avail > 512u ? 512u : (size_t)avail;
        for (size_t i = 0u; i < chunk; ++i)
            S->dec_rx_tmp[i] = S->rx_ring[(rd + (uint32_t)i) & CW_RX_RING_MASK];
        __atomic_store_n(&S->rx_rd, rd + (uint32_t)chunk, __ATOMIC_RELEASE);

        int32_t pf = S->sk->frame_cnt;
        cw_skimmer_feed(S->sk, S->dec_rx_tmp, (unsigned)chunk, NULL);
        if (S->sk->frame_cnt > pf) {
            if (S->state_sem > 0)
                K->rtos.sem_wait(S->state_sem, FXP_WAIT_FOREVER);
            for (int32_t f = pf; f < S->sk->frame_cnt; ++f)
                push_fft_to_visuals(S->sk->spec_hist[f & 15], (f & 1) == 0);
            sync_slots_from_skimmer(K->time.now_ms());
            if (S->state_sem > 0)
                K->rtos.sem_signal(S->state_sem);
            __atomic_fetch_add(&S->rx_frames, (uint32_t)(S->sk->frame_cnt - pf), __ATOMIC_RELEASE);
            S->ui_dirty = 1u;
        }
        if (__atomic_load_n(&S->stop_req, __ATOMIC_ACQUIRE))
            break;
    }
}

static void cw_rf_push_frame_locked(const struct fxp_scope_frame *fr)
{
    if (!S->rf_wf_ring || !fr)
        return;
    uint8_t *col = S->rf_wf_ring + (size_t)S->rf_wf_head * WF_H;
    uint32_t sum = 0u;
    uint8_t raw_max = 0u;
    for (int row = 0; row < WF_H; ++row) {
        int b0 = ((WF_H - 1 - row) * (int)FXP_SCOPE_BINS) / WF_H;
        int b1 = ((WF_H - row) * (int)FXP_SCOPE_BINS) / WF_H;
        if (b1 <= b0) b1 = b0 + 1;
        if (b1 > (int)FXP_SCOPE_BINS) b1 = (int)FXP_SCOPE_BINS;
        uint8_t mx = 0u;
        for (int b = b0; b < b1; ++b) {
            uint8_t v = fr->bins[b];
            if (v > mx) mx = v;
        }
        col[row] = mx;
        sum += mx;
        if (mx > raw_max) raw_max = mx;
    }
    if (raw_max == 0u) {
        for (int row = 0; row < WF_H; ++row)
            S->rf_spec_live[row] = (uint8_t)(((int)S->rf_spec_live[row] * 55) / 100);
        S->rf_wf_head = (S->rf_wf_head + 1u) % RF_WF_W;
        return;
    }
    static const int gain_off[4] = { 0, -18, -36, 18 };
    int fl = (int)(sum / (uint32_t)WF_H) - 10 + gain_off[S->gain_mode & 3u];
    if (fl < 0) fl = 0;
    for (int row = 0; row < WF_H; ++row) {
        int v = ((int)col[row] - fl) * 3 / 2;
        if (v < 0) v = 0;
        if (v > 255) v = 255;
        col[row] = (uint8_t)v;
        S->rf_spec_live[row] = (uint8_t)(((int)S->rf_spec_live[row] * 55 + v * 45) / 100);
    }
    S->rf_wf_head = (S->rf_wf_head + 1u) % RF_WF_W;
}

static void cw_pump_scope(void)
{
    if (!K || !S || !S->has_scope)
        return;
    struct fxp_radio_state rs;
    K->radio.get_state(&rs);
    uint64_t vfo = rs.active_vfo ? rs.vfo_b_hz : rs.vfo_a_hz;
    if (vfo != S->rf_last_vfo_hz) {
        if (S->state_sem > 0)
            K->rtos.sem_wait(S->state_sem, FXP_WAIT_FOREVER);
        cw_rf_shift_vfo_locked(vfo);
        if (S->state_sem > 0)
            K->rtos.sem_signal(S->state_sem);
        S->ui_dirty = 1u;
    }

    int got_any = 0;
    while (K->scope.rx_read(&S->scope_tmp) > 0) {
        if (__atomic_load_n(&S->hold, __ATOMIC_ACQUIRE) ||
            __atomic_load_n(&S->tx_state, __ATOMIC_ACQUIRE) != CW_TX_IDLE)
            continue;
        if (S->state_sem > 0)
            K->rtos.sem_wait(S->state_sem, FXP_WAIT_FOREVER);
        cw_rf_push_frame_locked(&S->scope_tmp);
        if (S->state_sem > 0)
            K->rtos.sem_signal(S->state_sem);
        __atomic_fetch_add(&S->rf_frames, 1u, __ATOMIC_RELEASE);
        got_any = 1;
    }
    if (got_any)
        S->ui_dirty = 1u;
}

static void cw_cat_init_sync(void)
{
    if (!K || !S || S->cat_init_done)
        return;
    S->cat_init_done = 1u;

    char resp[32];
    int got_span = 0, got_mode = 0;
    if (K->radio.cat_cmd("SS05;", resp, sizeof(resp), 80u) >= 5 &&
        resp[0] == 'S' && resp[1] == 'S' && resp[2] == '0' && resp[3] == '5' &&
        resp[4] >= '0' && resp[4] <= '9') {
        S->orig_scope_span = (uint8_t)(resp[4] - '0');
        got_span = 1;
    }
    if (K->radio.cat_cmd("SS06;", resp, sizeof(resp), 80u) >= 5 &&
        resp[0] == 'S' && resp[1] == 'S' && resp[2] == '0' && resp[3] == '6' &&
        ((resp[4] >= '0' && resp[4] <= '9') || (resp[4] >= 'A' && resp[4] <= 'B'))) {
        S->orig_scope_mode = (uint8_t)resp[4];
        got_mode = 1;
    }
    if (got_span && got_mode)
        S->orig_scope_valid = 1u;

    if (K->radio.cat_cmd("SH0;", resp, sizeof(resp), 80u) >= 6 &&
        resp[0] == 'S' && resp[1] == 'H' && resp[2] == '0' && resp[3] == '0' &&
        resp[4] >= '0' && resp[4] <= '9' && resp[5] >= '0' && resp[5] <= '9') {
        uint32_t idx = (uint32_t)((resp[4] - '0') * 10 + (resp[5] - '0'));
        struct fxp_radio_state rs;
        K->radio.get_state(&rs);
        if ((rs.mode == FXP_MODE_CW_L || rs.mode == FXP_MODE_CW_U) && idx < 22u)
            S->filter_hz = CW_SH_TABLE[idx];
        else if (idx >= 1u && idx <= 23u)
            S->filter_hz = (uint16_t)(idx * 150u);
        S->ui_dirty = 1u;
    }

    if (S->has_scope) {
        cw_send_scope_center_cat();
        cw_send_scope_span_cat(S->rf_span_idx);
    }
}

static void cw_decode_task(void *arg)
{
    (void)arg;
    cw_cat_init_sync();
    while (!__atomic_load_n(&S->stop_req, __ATOMIC_ACQUIRE)) {
        uint32_t ptn = 0u;
        K->rtos.flg_wait(S->dec_flg, CW_DEC_FLG_DATA | CW_DEC_FLG_RESET | CW_DEC_FLG_STOP,
                         FXP_FLG_WAIT_OR | FXP_FLG_WAIT_CLR, &ptn, 40u);
        if (__atomic_load_n(&S->stop_req, __ATOMIC_ACQUIRE))
            break;
        process_decode_step();
    }
}

void cw_app_handle_qsy(void)
{
    if (!K || !S)
        return;
    if (__atomic_load_n(&S->tx_state, __ATOMIC_ACQUIRE) != CW_TX_IDLE)
        return;

    if (S->state_sem > 0)
        K->rtos.sem_wait(S->state_sem, FXP_WAIT_FOREVER);
    struct cw_ui_slot sl = S->slots[S->selected_slot];
    if (S->state_sem > 0)
        K->rtos.sem_signal(S->state_sem);

    if (!sl.active || !sl.hz) {
        cw_app_toast("NO CH", 1000u);
        return;
    }
    struct fxp_radio_state rs;
    K->radio.get_state(&rs);
    int32_t delta = (int32_t)sl.hz - (int32_t)(rs.cw_pitch_hz ? rs.cw_pitch_hz : 700u);
    int lower = (rs.mode == FXP_MODE_LSB || rs.mode == FXP_MODE_CW_L || rs.mode == FXP_MODE_DATA_L);
    uint64_t cur = rs.active_vfo ? rs.vfo_b_hz : rs.vfo_a_hz;
    int64_t nxt = (int64_t)cur + (lower ? -delta : delta);
    if (nxt < 30000ll)
        nxt = 30000ll;
    if (fxp_cat_set_freq_hz(K, rs.active_vfo, (uint64_t)nxt) == 0) {
        S->last_vfo_hz = (uint64_t)nxt;
        if (S->state_sem > 0)
            K->rtos.sem_wait(S->state_sem, FXP_WAIT_FOREVER);
        cw_rf_shift_vfo_locked((uint64_t)nxt);
        if (S->state_sem > 0)
            K->rtos.sem_signal(S->state_sem);
        cw_app_request_discontinuity();
        char msg[28];
        fxp_rt_snprintf(msg, sizeof(msg), "QSY %ukHz", (unsigned)((uint64_t)nxt / 1000ull));
        cw_app_toast(msg, 1200u);
    }
}

void cw_app_handle_hold(void)
{
    if (!S)
        return;
    uint8_t next = (uint8_t)(!__atomic_load_n(&S->hold, __ATOMIC_ACQUIRE));
    __atomic_store_n(&S->hold, next, __ATOMIC_RELEASE);
    S->ui_dirty = 1u;
}

void cw_app_handle_clear(void)
{
    if (!S)
        return;
    cw_app_request_discontinuity();
    S->ui_dirty = 1u;
}

void cw_app_handle_save_txt(void)
{
    if (!K || !S)
        return;
    K->fs.mkdir("I:\\FTX-1\\PLUGINS");
    K->fs.mkdir("I:\\FTX-1\\PLUGINS\\DATA");
    K->fs.mkdir(CW_DATA_DIR);

    fxp_file_t *f = K->fs.fopen(CW_LOG_PATH, "ab");
    if (!f) {
        cw_app_toast("SD ERR", 1200u);
        return;
    }
    struct fxp_radio_state rs;
    K->radio.get_state(&rs);
    uint32_t khz = (uint32_t)(rs.vfo_a_hz / 1000ull);
    int saved = 0;

    if (S->state_sem > 0)
        K->rtos.sem_wait(S->state_sem, FXP_WAIT_FOREVER);
    for (int i = 0; i < MAX_SLOTS; ++i) {
        const struct cw_ui_slot *sl = &S->slots[i];
        if (!sl->active || !sl->text_len)
            continue;
        char line[224];
        int n = fxp_rt_snprintf(line, sizeof(line), "[%02u:%02u:%02u] CH%u %u+%uHz: %s\r\n",
                                (unsigned)sl->rtc_h, (unsigned)sl->rtc_m, (unsigned)sl->rtc_s,
                                (unsigned)(i + 1), (unsigned)khz, (unsigned)sl->hz, sl->text);
        if (n > 0) {
            size_t len = (size_t)n;
            if (len >= sizeof(line))
                len = sizeof(line) - 1u;
            K->fs.fwrite(line, len, f);
            ++saved;
        }
    }
    if (S->state_sem > 0)
        K->rtos.sem_signal(S->state_sem);

    K->fs.fclose(f);
    cw_app_toast(saved ? "SAVED CW_LOG.TXT" : "NO TEXT", 1200u);
}

static __attribute__((noinline)) void process_input_events(void)
{
    struct fxp_input_event ev;
    while (K->input.poll(&ev)) {
        if (ev.type == FXP_IN_KEY && ev.action == FXP_KEY_PRESS) {
            if (ev.code == FXP_KEY_BACK) {
                if (S->kb_open) {
                    S->kb_open = 0u;
                    S->ui_dirty = 1u;
                } else if (__atomic_load_n(&S->tx_state, __ATOMIC_ACQUIRE) != CW_TX_IDLE) {
                    cw_app_abort_tx(1);
                } else {
                    S->running = 0u;
                }
            } else if (ev.code == FXP_KEY_SUB_DIAL) {
                cw_ui_focus_activate();
            }
        } else if (ev.type == FXP_IN_DIAL) {
            /* MAIN, VOL, SQL are passed through to stock radio; SUB dial selects focus */
            if (ev.code == FXP_DIAL_SUB)
                cw_ui_focus_step(ev.delta > 0 ? 1 : -1);
        } else if (ev.type == FXP_IN_TOUCH) {
            cw_ui_handle_touch(ev.action, (int)ev.x, (int)ev.y);
        }
    }
}

static void animate_ui(uint32_t now_ms)
{
    if (__atomic_load_n(&S->hold, __ATOMIC_ACQUIRE) ||
        (uint32_t)(now_ms - S->last_anim_ms) < 50u)
        return;
    S->last_anim_ms = now_ms;

    if (S->af_peak_px > 2u) {
        S->af_peak_px = (uint8_t)((S->af_peak_px * 15u) >> 4);
        S->ui_dirty = 1u;
    }

    if (S->state_sem > 0)
        K->rtos.sem_wait(S->state_sem, FXP_WAIT_FOREVER);
    for (int i = 0; i < MAX_SLOTS; ++i) {
        if (!S->slots[i].live_key && S->key_glow[i] > 15u) {
            S->key_glow[i] = (uint8_t)((S->key_glow[i] * 4u) / 5u);
            S->ui_dirty = 1u;
        }
        struct cw_ui_slot *sl = &S->slots[i];
        if (sl->active && sl->split_pos > HIST_COLS &&
            (int32_t)(now_ms - sl->pause_until_ms) >= 0 &&
            (uint32_t)(now_ms - sl->last_scroll_ms) >= MARQUEE_STEP_MS) {
            unsigned mx = sl->split_pos - HIST_COLS;
            sl->scroll_off = (sl->scroll_off < mx) ? (uint8_t)(sl->scroll_off + 1u) : 0u;
            sl->last_scroll_ms = now_ms;
            S->ui_dirty = 1u;
        }
    }
    if (S->state_sem > 0)
        K->rtos.sem_signal(S->state_sem);
}

static int cw_main(const struct fxp_v2_ctx *k)
{
    if (!k || k->abi_version != FXP_ABI_VERSION || k->mem_count == 0u || !k->mem)
        return -1;
    K = k;
    if (init_memory_pools(k, &S) != 0) {
        K = NULL;
        return -1;
    }

    S->sk = (struct cw_skimmer *)cw_mem_alloc_bulk(sizeof(struct cw_skimmer), 16u);
    S->wf_ring = (uint8_t *)cw_mem_alloc_bulk((size_t)WF_W * WF_BINS, 32u);
    S->rf_wf_ring = (uint8_t *)cw_mem_alloc_bulk((size_t)RF_WF_W * WF_H, 32u);
    S->rx_ring = (int16_t *)cw_mem_alloc_bulk((size_t)CW_RX_RING_CAP * sizeof(int16_t), 32u);
    void *aud_stack = cw_mem_alloc_fast(CW_AUD_STACK_BYTES, 16u);
    void *dec_stack = cw_mem_alloc_bulk(CW_DEC_STACK_BYTES, 16u);
    if (!S->sk || !S->wf_ring || !S->rf_wf_ring || !S->rx_ring || !aud_stack || !dec_stack) {
        S = NULL;
        K = NULL;
        return -1;
    }
    fxp_rt_memset(S->wf_ring, 0, (size_t)WF_W * WF_BINS);
    fxp_rt_memset(S->rf_wf_ring, 0, (size_t)RF_WF_W * WF_H);
    fxp_rt_memset(S->rx_ring, 0, (size_t)CW_RX_RING_CAP * sizeof(int16_t));

    S->aud_flg = k->rtos.flg_create();
    S->dec_flg = k->rtos.flg_create();
    S->state_sem = k->rtos.sem_create(1, 1);

    cw_ui_init_tables(S);
    cw_skimmer_init(S->sk);

    init_default_cfg(&S->cfg);
    if (cw_cfg_load(&S->cfg) != 0 || S->cfg.magic != CW_APP_MAGIC)
        init_default_cfg(&S->cfg);
    S->gain_mode = S->cfg.gain_mode & 3u;
    S->has_scope = fxp_has_scope(k) ? 1u : 0u;
    S->view_mode = (S->has_scope && S->cfg.view_mode < CW_VIEW_COUNT) ? S->cfg.view_mode : CW_VIEW_DUAL;
    S->rf_span_idx = S->cfg.rf_span_idx < CW_RF_SPAN_COUNT ? S->cfg.rf_span_idx : 1u;
    S->rf_snap = S->cfg.rf_snap ? 1u : 0u;
    S->focus_id = CW_FOC_SK_SEND;

    struct fxp_radio_state rs;
    k->radio.get_state(&rs);
    S->last_vfo_hz = rs.active_vfo ? rs.vfo_b_hz : rs.vfo_a_hz;
    S->rf_last_vfo_hz = S->last_vfo_hz;
    S->last_mode = rs.mode;
    S->last_pitch_hz = rs.cw_pitch_hz ? rs.cw_pitch_hz : 700u;
    S->filter_hz = rs.filter_hz ? rs.filter_hz : 500u;
    if (S->cfg.tx_tone_hz < 300u || S->cfg.tx_tone_hz > 2700u)
        S->cfg.tx_tone_hz = S->last_pitch_hz;
    if (!S->cfg.tx_text[0])
        cw_app_set_macro_cq();
    if (rs.mode == FXP_MODE_CW_L || rs.mode == FXP_MODE_CW_U)
        cw_skimmer_set_preferred(S->sk, S->last_pitch_hz);

    /* Forward S-DX, PWR_LOCK, and MAIN dial to stock radio */
    k->input.set_key_passthrough(FXP_KEY_SDX, 1);
    k->input.set_key_passthrough(FXP_KEY_PWR_LOCK, 1);
    k->input.set_dial_passthrough(FXP_DIAL_MAIN, 1);

    k->audio.set_sample_rate(16000u);
    S->aud_task = k->rtos.task_create(cw_audio_task, S, aud_stack, CW_AUD_STACK_BYTES, FXP_PRIO_AUDIO, "cw-aud");
    S->dec_task = k->rtos.task_create(cw_decode_task, S, dec_stack, CW_DEC_STACK_BYTES, FXP_PRIO_BG, "cw-dec");
    k->audio.rx_enable(1, S->aud_flg, CW_AUD_FLG_RX);
    if (S->has_scope)
        k->scope.rx_enable(1, 0, 0u);

    S->running = 1u;
    S->ui_dirty = 1u;
    cw_ui_draw_frame(S);
    S->last_draw_ms = k->time.now_ms();
    S->ui_dirty = 0u;

    while (S->running && !k->exit_requested()) {
        k->pump();
        if (S->aud_task < 0)
            pump_audio_rx_and_tx();
        if (S->dec_task < 0) {
            if (!S->cat_init_done)
                cw_cat_init_sync();
            process_decode_step();
        }
        cw_pump_scope();

        process_input_events();

        uint32_t now_ms = k->time.now_ms();
        cw_app_service_tx(now_ms);
        animate_ui(now_ms);

        if (S->toast_msg[0] && (int32_t)(now_ms - S->toast_until_ms) >= 0) {
            S->toast_msg[0] = '\0';
            S->ui_dirty = 1u;
        }

        if (S->running && (S->ui_dirty || (uint32_t)(now_ms - S->last_draw_ms) >= 100u)) {
            S->ui_dirty = 0u;
            cw_ui_draw_frame(S);
            S->last_draw_ms = now_ms;
        }
        if (S->running)
            k->rtos.delay_ms(16u);
    }

    /* Clean self-teardown: leave zero active TX/RX/tasks behind */
    k->audio.rx_enable(0, 0, 0u);
    if (S->has_scope)
        k->scope.rx_enable(0, 0, 0u);
    if (S->orig_scope_valid) {
        char cmd[12];
        cmd[0] = 'S'; cmd[1] = 'S'; cmd[2] = '0'; cmd[3] = '5';
        cmd[4] = (char)('0' + (S->orig_scope_span % 10u));
        cmd[5] = '0'; cmd[6] = '0'; cmd[7] = '0'; cmd[8] = '0';
        cmd[9] = ';'; cmd[10] = '\0';
        k->radio.cat_cmd(cmd, NULL, 0u, 0u);
        cmd[3] = '6';
        cmd[4] = (char)S->orig_scope_mode;
        k->radio.cat_cmd(cmd, NULL, 0u, 0u);
    }
    uint8_t cur_tx = __atomic_load_n(&S->tx_state, __ATOMIC_ACQUIRE);
    if (cur_tx == CW_TX_STREAM || cur_tx == CW_TX_DRAINING ||
        k->audio.tx_state() != FXP_TX_STATE_IDLE)
        k->audio.tx_abort();
    if (cur_tx == CW_TX_HW_CW || S->hw_cw_ever_used) {
        k->radio.cw_abort();
#ifdef CW_SIM_TEST
        g_sim_hw_abort_count++;
#endif
    }

    __atomic_store_n(&S->stop_req, 1, __ATOMIC_RELEASE);
    if (S->aud_flg > 0)
        k->rtos.flg_set(S->aud_flg, CW_AUD_FLG_STOP);
    if (S->dec_flg > 0)
        k->rtos.flg_set(S->dec_flg, CW_DEC_FLG_STOP);
    if (S->aud_task >= 0)
        k->rtos.task_join(S->aud_task, 1000u);
    if (S->dec_task >= 0)
        k->rtos.task_join(S->dec_task, 1500u);
    if (S->aud_flg > 0)
        k->rtos.flg_delete(S->aud_flg);
    if (S->dec_flg > 0)
        k->rtos.flg_delete(S->dec_flg);
    if (S->state_sem > 0)
        k->rtos.sem_delete(S->state_sem);

    S->cfg.gain_mode = S->gain_mode & 3u;
    S->cfg.view_mode = S->view_mode;
    S->cfg.rf_span_idx = S->rf_span_idx;
    S->cfg.rf_snap = S->rf_snap;
    cw_cfg_save(&S->cfg);
    S = NULL;
    K = NULL;
    return 0;
}

FXP_DECLARE_PLUGIN(cw_main);

#ifdef CW_SIM_TEST
int cw_sim_slot_info(int idx, int *out_active, int *out_hz, int *out_wpm, char *out_text, size_t cap)
{
    if (!S || idx < 0 || idx >= MAX_SLOTS)
        return -1;
    if (S->state_sem > 0)
        K->rtos.sem_wait(S->state_sem, FXP_WAIT_FOREVER);
    const struct cw_ui_slot *sl = &S->slots[idx];
    if (out_active) *out_active = (int)sl->active;
    if (out_hz) *out_hz = (int)sl->hz;
    if (out_wpm) *out_wpm = (int)sl->wpm;
    if (out_text && cap)
        fxp_rt_strlcpy(out_text, sl->text, cap);
    if (S->state_sem > 0)
        K->rtos.sem_signal(S->state_sem);
    return 0;
}

int      cw_sim_selected_slot(void) { return S ? (int)S->selected_slot : -1; }
int      cw_sim_hold(void)          { return S ? (int)S->hold : 0; }
int      cw_sim_gain_mode(void)     { return S ? (int)S->gain_mode : 0; }
int      cw_sim_view_mode(void)     { return S ? (int)S->view_mode : -1; }
int      cw_sim_rf_span_idx(void)   { return S ? (int)S->rf_span_idx : -1; }
int      cw_sim_rf_snap(void)       { return S ? (int)S->rf_snap : 0; }
uint32_t cw_sim_rf_frames(void)     { return S ? __atomic_load_n(&S->rf_frames, __ATOMIC_ACQUIRE) : 0u; }
int      cw_sim_focus_id(void)      { return S ? (int)S->focus_id : -1; }
unsigned cw_sim_filter_hz(void)     { return S ? (unsigned)S->filter_hz : 0u; }
int      cw_sim_kb_open(void)       { return S ? (int)S->kb_open : 0; }
int      cw_sim_tx_state(void)      { return S ? (int)__atomic_load_n(&S->tx_state, __ATOMIC_ACQUIRE) : 0; }
unsigned cw_sim_tx_wpm(void)        { return S ? (unsigned)cw_app_current_tx_wpm() : 0u; }
unsigned cw_sim_tx_hz(void)         { return S ? (unsigned)cw_app_current_tx_hz() : 0u; }
uint32_t cw_sim_rx_frames(void)     { return S ? __atomic_load_n(&S->rx_frames, __ATOMIC_ACQUIRE) : 0u; }
const char *cw_sim_tx_text(void)    { return S ? S->cfg.tx_text : ""; }

size_t          cw_sim_tx_capture_count(void) { return g_sim_tx_count; }
const int16_t  *cw_sim_tx_capture_ptr(void)   { return g_sim_tx_pcm; }
const char     *cw_sim_hw_cw_text(void)       { return g_sim_hw_cw_text; }
unsigned        cw_sim_hw_cw_wpm(void)        { return (unsigned)g_sim_hw_cw_wpm; }
uint32_t        cw_sim_hw_send_count(void)    { return g_sim_hw_send_count; }
uint32_t        cw_sim_hw_abort_count(void)   { return g_sim_hw_abort_count; }
void            cw_sim_reset_hw_counters(void)
{
    g_sim_hw_cw_text[0] = '\0';
    g_sim_hw_cw_wpm = 0u;
    g_sim_hw_send_count = 0u;
    g_sim_hw_abort_count = 0u;
    g_sim_tx_count = 0u;
}
#endif
