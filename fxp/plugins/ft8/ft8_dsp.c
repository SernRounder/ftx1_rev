#include "ft8_app.h"
#include "js8_codec.h"
#include <ft8/constants.h>
#include <ft8/decode.h>
#include <ft8/encode.h>
#include <ft8/message.h>

#define FT8_PI            3.14159265358979f
#define FT8_TWO_PI        6.28318530717959f
#define FT8_HOP_SAMP      (FT8_SYMBOL_SAMPLES / 2u) /* 640 @ 8 kHz (2x time OSR) */
#define FT8_FREQ_OSR      2u
#define FT8_TIME_OSR      2u
#define FT8_FFT_BINS      ((FT8_NFFT / 2u) + 1u)    /* 1281 complex bins */
#define FT8_MIN_F_IDX     (FT8_MIN_BIN * FT8_FREQ_OSR) /* 64 = 200 Hz */
#define FT8_HASH_CAP      64u
#define FT8_GF_HALF       240u                      /* 1.5 symbols * 160 */
#define FT8_SIN_LUT_BITS  10u
#define FT8_SIN_LUT_SIZE  (1u << FT8_SIN_LUT_BITS)
#define FT8_SIN_LUT_MASK  (FT8_SIN_LUT_SIZE - 1u)
#define FT8_SUB_SEG_SYMS  4

enum {
    FT4_SPS = 384,
    FT4_WINDOW = 2 * FT4_SPS,
    FT4_NFFT = 1024,
    FT4_MIN_BIN = 10,
    FT4_NUM_BINS = 135,
    FT4_MAX_BLOCKS = 156,
};

_Static_assert(FT4_MAX_BLOCKS * FT4_NUM_BINS <= FT8_MAX_BLOCKS * FT8_NUM_BINS,
               "FT4 waterfall must fit in the FT8 buffers");
_Static_assert(FT4_NN <= FT8_MAX_TX_SYMBOLS, "FT4 tones must fit in the TX buffer");

struct ft8_hash_slot {
    uint32_t n22;
    char     call[14];
    uint8_t  used;
};

struct ft8_sub_item {
    ftx_message_t msg;
    float         f0_hz;
    int32_t       t0_samp;
};

struct ft8_dsp_ctx {
    const struct fxp_v2_ctx *k;
    int      state_sem;
    float    *spec_live;
    float    *spec_peak;
    uint8_t  *wf_vis;
    uint32_t *wf_vis_head;

    /* RX plane buffers (exclusive to ft8-aud) */
    int16_t  *pcm_ring;
    uint8_t  *wf_mag_rx;
    void     *fft_cfg_rx;
    void     *ft4_fft_cfg_rx;
    float    *fft_in_rx;
    float    *fft_out_rx;
    uint8_t   row_vis_rx[FT8_WF_VIS_BINS];

    /* Worker plane buffers (exclusive to ft8-dec while worker_busy == 1) */
    int16_t  *pcm_work;
    uint8_t  *wf_mag_work;
    void     *fft_cfg_work;
    void     *ft4_fft_cfg_work;
    float    *fft_in_work;
    float    *fft_out_work;

    /* Shared read-only tables after init */
    float    *hann_win;
    float     ft4_hann_win[FT4_NFFT];
    float    *sin_lut;
    float     gfsk_pulse[FT8_GF_HALF + 1u];
    float     ft4_gfsk_pulse[FT8_GF_HALF + 1u];

    /* RX slot state & lockless reset handshake */
    volatile uint32_t pcm_len;
    volatile uint32_t proc_blocks;
    volatile uint32_t rx_reset_req;
    volatile uint32_t rx_reset_ack;
    volatile uint8_t  rx_frozen;
    volatile uint8_t  slot_ready_flag;
    volatile uint32_t local_grid;
    volatile uint8_t  requested_mode;
    uint8_t  rx_mode;

    /* Worker job state */
    uint32_t sealed_len;
    uint32_t work_num_blocks;
    uint32_t snap_blocks;
    uint32_t decode_grid;
    uint8_t  pending_parity;
    uint8_t  work_mode;
    struct ft8_sub_item sub_q[FT8_MAX_RESULTS];
    ftx_candidate_t     cands[FT8_CANDIDATES];
    uint16_t            seen_hashes[FT8_MAX_RESULTS];

    volatile uint8_t worker_busy;
    volatile uint8_t results_ready;
    volatile uint8_t results_parity;
    uint8_t          slot_first_ingest;
    uint16_t         result_count;
    uint16_t         ingested_count;
    struct ft8_rx_row results[FT8_MAX_RESULTS];

    struct ft8_hash_slot hash_tab[FT8_HASH_CAP];
    uint8_t              hash_wr;
    ftx_callsign_hash_interface_t hash_if;

    uint8_t  tx_tones[FT8_MAX_TX_SYMBOLS];
    uint8_t  tx_mode;
    uint32_t tx_pos;
    float    tx_freq_hz;
    float    tx_phase;
};

static struct ft8_dsp_ctx *g_hash_ctx = NULL;

static float fast_exp_neg(float u)
{
    if (u <= 0.0f) return 1.0f;
    if (u >= 28.0f) return 0.0f;
    float r = 1.0f - u * (1.0f / 256.0f);
    for (int i = 0; i < 8; ++i)
        r *= r;
    return r;
}

static float fast_erff(float x)
{
    float ax = (x < 0.0f) ? -x : x;
    if (ax > 4.2f)
        return (x < 0.0f) ? -1.0f : 1.0f;
    float t = 1.0f / (1.0f + 0.3275911f * ax);
    float y = 1.0f - (((((1.061405429f * t - 1.453152027f) * t + 1.421413741f) * t - 0.284496736f) * t + 0.254829592f) * t)
                     * fast_exp_neg(ax * ax);
    return (x < 0.0f) ? -y : y;
}

static void init_gfsk_pulse(float half_pulse[FT8_GF_HALF + 1u], float bt)
{
    /* Frequency pulse over [0, 1.5] symbols, mirrored at 1.5. */
    const float c = 2.6683986f * bt;
    for (uint32_t i = 0u; i <= FT8_GF_HALF; ++i) {
        float t = ((float)i / (float)FT8_GF_HALF) * 1.5f;
        half_pulse[i] = 0.5f * (fast_erff(c * (t - 1.0f)) - fast_erff(c * (t - 2.0f)));
    }
    float area = 0.0f;
    for (uint32_t i = 0u; i < FT8_GF_HALF; ++i)
        area += half_pulse[i] + half_pulse[i + 1u];
    float scale = (float)FT8_GF_HALF / (1.5f * area);
    for (uint32_t i = 0u; i <= FT8_GF_HALF; ++i)
        half_pulse[i] *= scale;
}

static inline float gfsk_pulse_sym(const struct ft8_dsp_ctx *d, uint32_t offset_samp)
{
    if (offset_samp >= 3u * FT8_TX_SPS)
        return 0.0f;
    uint32_t mir = (offset_samp <= (3u * FT8_TX_SPS) / 2u)
                 ? offset_samp
                 : (3u * FT8_TX_SPS - offset_samp);
    uint32_t idx = mir >> 3;
    uint32_t frac = mir & 7u;
    if (idx >= FT8_GF_HALF)
        return d->gfsk_pulse[FT8_GF_HALF];
    float a = d->gfsk_pulse[idx];
    float b = d->gfsk_pulse[idx + 1u];
    return a + ((b - a) * (float)frac) * 0.125f;
}

static bool cb_lookup_hash(ftx_callsign_hash_type_t type, uint32_t hash, char *callsign)
{
    struct ft8_dsp_ctx *d = g_hash_ctx;
    if (!d || !callsign)
        return false;
    uint32_t mask = (type == FTX_CALLSIGN_HASH_22_BITS) ? 0x3FFFFFu :
                    (type == FTX_CALLSIGN_HASH_12_BITS) ? 0xFFFu : 0x3FFu;
    uint32_t shift = (type == FTX_CALLSIGN_HASH_22_BITS) ? 0u :
                     (type == FTX_CALLSIGN_HASH_12_BITS) ? 10u : 12u;
    if (d->state_sem > 0)
        d->k->rtos.sem_wait(d->state_sem, FXP_WAIT_FOREVER);
    bool found = false;
    for (uint32_t i = 0u; i < FT8_HASH_CAP; ++i) {
        if (!d->hash_tab[i].used)
            continue;
        if (((d->hash_tab[i].n22 >> shift) & mask) == (hash & mask)) {
            fxp_rt_strlcpy(callsign, d->hash_tab[i].call, 14u);
            found = true;
            break;
        }
    }
    if (d->state_sem > 0)
        d->k->rtos.sem_signal(d->state_sem);
    return found;
}

static void cb_save_hash(const char *callsign, uint32_t n22)
{
    struct ft8_dsp_ctx *d = g_hash_ctx;
    if (!d || !callsign || !callsign[0])
        return;
    if (d->state_sem > 0)
        d->k->rtos.sem_wait(d->state_sem, FXP_WAIT_FOREVER);
    for (uint32_t i = 0u; i < FT8_HASH_CAP; ++i) {
        if (d->hash_tab[i].used && d->hash_tab[i].n22 == n22) {
            fxp_rt_strlcpy(d->hash_tab[i].call, callsign, 14u);
            goto unlock;
        }
    }
    struct ft8_hash_slot *slot = &d->hash_tab[d->hash_wr % FT8_HASH_CAP];
    slot->n22 = n22;
    fxp_rt_strlcpy(slot->call, callsign, 14u);
    slot->used = 1u;
    d->hash_wr++;
unlock:
    if (d->state_sem > 0)
        d->k->rtos.sem_signal(d->state_sem);
}

static void compute_block_fft_core(struct ft8_dsp_ctx *d, const int16_t *pcm_src, uint32_t block_idx,
                                   void *fft_cfg, float *fft_in, float *fft_out, uint8_t *wf_mag_dst,
                                   int update_vis)
{
    const float inv_scale = 1.0f / (32768.0f * (float)(FT8_NFFT >> 1));

    for (uint32_t t_sub = 0u; t_sub < FT8_TIME_OSR; ++t_sub) {
        uint32_t start = (block_idx * FT8_TIME_OSR + t_sub) * FT8_HOP_SAMP;
        const int16_t *src = pcm_src + start;
        for (uint32_t n = 0u; n < FT8_NFFT; ++n)
            fft_in[n] = (float)src[n] * d->hann_win[n];
        d->k->dsp.fft_r2c_exec(fft_cfg, fft_in, fft_out);

        for (uint32_t f_sub = 0u; f_sub < FT8_FREQ_OSR; ++f_sub) {
            uint8_t *dst = wf_mag_dst +
                (((block_idx * FT8_TIME_OSR + t_sub) * FT8_FREQ_OSR + f_sub) * FT8_NUM_BINS);
            for (uint32_t k = 0u; k < FT8_NUM_BINS; ++k) {
                uint32_t b = FT8_MIN_F_IDX + 2u * k + f_sub;
                float re = fft_out[2u * b + 0u] * inv_scale;
                float im = fft_out[2u * b + 1u] * inv_scale;
                float p2 = re * re + im * im;
                float db = (p2 > 1e-12f) ? (10.0f * d->k->dsp.fast_log10f(p2)) : -120.0f;
                int v = (int)(2.0f * (db + 120.0f) + 0.5f);
                if (v < 0) v = 0;
                if (v > 255) v = 255;
                dst[k] = (uint8_t)v;

                if (update_vis && t_sub == 0u && f_sub == 0u) {
                    float vis_db = db + 110.0f;
                    if (vis_db < 0.0f) vis_db = 0.0f;
                    if (vis_db > 100.0f) vis_db = 100.0f;
                    if (d->spec_live)
                        d->spec_live[k] = d->spec_live[k] * 0.55f + vis_db * 0.45f;
                    if (d->spec_peak && d->spec_live && d->spec_live[k] > d->spec_peak[k])
                        d->spec_peak[k] = d->spec_live[k];
                    if (k < FT8_WF_VIS_BINS) {
                        int pv = (int)(vis_db * 2.55f);
                        if (pv > 255) pv = 255;
                        d->row_vis_rx[k] = (uint8_t)pv;
                    }
                }
            }
        }
        if (update_vis && t_sub == 0u && d->wf_vis && d->wf_vis_head) {
            if (d->state_sem > 0)
                d->k->rtos.sem_wait(d->state_sem, FXP_WAIT_FOREVER);
            uint32_t h = *d->wf_vis_head % FT8_WF_VIS_ROWS;
            fxp_rt_memcpy(d->wf_vis + h * FT8_WF_VIS_BINS, d->row_vis_rx, FT8_WF_VIS_BINS);
            *d->wf_vis_head = (h + 1u) % FT8_WF_VIS_ROWS;
            if (d->state_sem > 0)
                d->k->rtos.sem_signal(d->state_sem);
        }
    }
}

static void compute_ft4_block(struct ft8_dsp_ctx *d, const int16_t *pcm, uint32_t block, int rx)
{
    void *cfg = rx ? d->ft4_fft_cfg_rx : d->ft4_fft_cfg_work;
    float *in = rx ? d->fft_in_rx : d->fft_in_work;
    float *out = rx ? d->fft_out_rx : d->fft_out_work;
    uint8_t *mag = rx ? d->wf_mag_rx : d->wf_mag_work;
    const float scale = 1.0f / (32768.0f * (FT4_NFFT / 2));
    for (unsigned t = 0; t < FT8_TIME_OSR; ++t) {
        const int16_t *src = pcm + block * FT4_SPS + t * (FT4_SPS / 2);
        /* Interpolate 768 samples to 1024 points so bins are spaced at exactly
           half a tone. The original 96 ms window defines the resolution. */
        for (unsigned n = 0; n < FT4_NFFT; ++n) {
            unsigned pos = n * 3u;
            unsigned i = pos / 4u;
            unsigned next = i + 1u < FT4_WINDOW ? i + 1u : i;
            in[n] = ((float)src[i] + ((float)src[next] - src[i]) * (0.25f * (float)(pos % 4u)))
                  * d->ft4_hann_win[n];
        }
        d->k->dsp.fft_r2c_exec(cfg, in, out);
        for (unsigned f = 0; f < FT8_FREQ_OSR; ++f) {
            uint8_t *row = mag + ((block * FT8_TIME_OSR + t) * FT8_FREQ_OSR + f) * FT4_NUM_BINS;
            for (unsigned k = 0; k < FT4_NUM_BINS; ++k) {
                unsigned b = (FT4_MIN_BIN + k) * FT8_FREQ_OSR + f;
                float re = out[2u * b] * scale, im = out[2u * b + 1u] * scale;
                float p2 = re * re + im * im;
                float db = p2 > 1e-12f ? 10.0f * d->k->dsp.fast_log10f(p2) : -120.0f;
                int v = (int)(2.0f * (db + 120.0f) + 0.5f);
                row[k] = (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
            }
        }
        if (rx && t == 0 && block % 3u == 0u) {
            const uint8_t *row = mag + block * 4u * FT4_NUM_BINS;
            if (d->state_sem > 0)
                d->k->rtos.sem_wait(d->state_sem, FXP_WAIT_FOREVER);
            for (unsigned i = 0; i < FT8_NUM_BINS; ++i) {
                unsigned bin = (200u * 48u + i * 300u + 250u) / 500u;
                unsigned k = bin > 2u * FT4_MIN_BIN ? bin - 2u * FT4_MIN_BIN : 0u;
                if (k >= 2u * FT4_NUM_BINS)
                    k = 2u * FT4_NUM_BINS - 1u;
                float v = 0.5f * row[(k & 1u) * FT4_NUM_BINS + k / 2u] - 10.0f;
                if (v < 0.0f) v = 0.0f;
                if (v > 100.0f) v = 100.0f;
                d->spec_live[i] = d->spec_live[i] * 0.55f + v * 0.45f;
                if (i < FT8_WF_VIS_BINS)
                    d->row_vis_rx[i] = (uint8_t)(v * 2.55f);
            }
            uint32_t h = *d->wf_vis_head % FT8_WF_VIS_ROWS;
            fxp_rt_memcpy(d->wf_vis + h * FT8_WF_VIS_BINS, d->row_vis_rx, FT8_WF_VIS_BINS);
            *d->wf_vis_head = (h + 1u) % FT8_WF_VIS_ROWS;
            if (d->state_sem > 0)
                d->k->rtos.sem_signal(d->state_sem);
        }
    }
}

struct ft8_dsp_ctx *ft8_dsp_init(const struct fxp_v2_ctx *k,
                                 float *spec_live, float *spec_peak,
                                 uint8_t *wf_vis, uint32_t *wf_vis_head,
                                 int state_sem)
{
    if (!k)
        return NULL;
    struct ft8_dsp_ctx *d = (struct ft8_dsp_ctx *)ft8_mem_alloc_fast(sizeof(*d), 16u);
    if (!d)
        return NULL;
    fxp_rt_memset(d, 0, sizeof(*d));

    d->k = k;
    d->state_sem = state_sem;
    d->spec_live = spec_live;
    d->spec_peak = spec_peak;
    d->wf_vis = wf_vis;
    d->wf_vis_head = wf_vis_head;
    g_hash_ctx = d;
    d->hash_if.lookup_hash = cb_lookup_hash;
    d->hash_if.save_hash = cb_save_hash;

    size_t fft_bytes = 0u;
    k->dsp.fft_r2c_init(FT8_NFFT, NULL, &fft_bytes);

    /* Allocate large VRAM buffers first, small FAST tables from fast pool */
    d->pcm_ring    = (int16_t *)ft8_mem_alloc_bulk(FT8_PCM_CAP * sizeof(int16_t), 16u);
    d->pcm_work    = (int16_t *)ft8_mem_alloc_bulk(FT8_PCM_CAP * sizeof(int16_t), 16u);
    d->wf_mag_rx   = (uint8_t *)ft8_mem_alloc_bulk((size_t)FT8_MAX_BLOCKS * 4u * FT8_NUM_BINS, 16u);
    d->wf_mag_work = (uint8_t *)ft8_mem_alloc_bulk((size_t)FT8_MAX_BLOCKS * 4u * FT8_NUM_BINS, 16u);
    d->hann_win    = (float *)ft8_mem_alloc_bulk(FT8_NFFT * sizeof(float), 16u);
    d->fft_in_rx   = (float *)ft8_mem_alloc_bulk(FT8_NFFT * sizeof(float), 16u);
    d->fft_out_rx  = (float *)ft8_mem_alloc_bulk(FT8_FFT_BINS * 2u * sizeof(float), 16u);
    d->fft_in_work = (float *)ft8_mem_alloc_bulk(FT8_NFFT * sizeof(float), 16u);
    d->fft_out_work= (float *)ft8_mem_alloc_bulk(FT8_FFT_BINS * 2u * sizeof(float), 16u);

    void *fft_buf_rx   = ft8_mem_alloc_fast(fft_bytes, 16u);
    void *fft_buf_work = ft8_mem_alloc_fast(fft_bytes, 16u);
    d->sin_lut         = (float *)ft8_mem_alloc_fast(FT8_SIN_LUT_SIZE * sizeof(float), 16u);

    if (!fft_buf_rx || !fft_buf_work || !d->sin_lut ||
        !d->pcm_ring || !d->pcm_work || !d->wf_mag_rx || !d->wf_mag_work ||
        !d->hann_win || !d->fft_in_rx || !d->fft_out_rx || !d->fft_in_work || !d->fft_out_work)
        return NULL;

    fxp_rt_memset(d->pcm_ring, 0, FT8_PCM_CAP * sizeof(int16_t));
    fxp_rt_memset(d->pcm_work, 0, FT8_PCM_CAP * sizeof(int16_t));
    fxp_rt_memset(d->wf_mag_rx, 0, (size_t)FT8_MAX_BLOCKS * 4u * FT8_NUM_BINS);
    fxp_rt_memset(d->wf_mag_work, 0, (size_t)FT8_MAX_BLOCKS * 4u * FT8_NUM_BINS);

    d->fft_cfg_rx   = k->dsp.fft_r2c_init(FT8_NFFT, fft_buf_rx, &fft_bytes);
    d->fft_cfg_work = k->dsp.fft_r2c_init(FT8_NFFT, fft_buf_work, &fft_bytes);
    size_t ft4_fft_bytes = 0u;
    k->dsp.fft_r2c_init(FT4_NFFT, NULL, &ft4_fft_bytes);
    void *ft4_rx = ft8_mem_alloc_fast(ft4_fft_bytes, 16u);
    void *ft4_work = ft8_mem_alloc_fast(ft4_fft_bytes, 16u);
    if (!d->fft_cfg_rx || !d->fft_cfg_work || !ft4_rx || !ft4_work)
        return NULL;
    d->ft4_fft_cfg_rx = k->dsp.fft_r2c_init(FT4_NFFT, ft4_rx, &ft4_fft_bytes);
    d->ft4_fft_cfg_work = k->dsp.fft_r2c_init(FT4_NFFT, ft4_work, &ft4_fft_bytes);
    if (!d->ft4_fft_cfg_rx || !d->ft4_fft_cfg_work)
        return NULL;

    for (uint32_t n = 0u; n < FT8_NFFT; ++n) {
        float ang = FT8_TWO_PI * (float)n / (float)(FT8_NFFT - 1u);
        d->hann_win[n] = 0.5f * (1.0f - k->dsp.fast_cosf(ang));
    }
    for (uint32_t i = 0u; i < FT8_SIN_LUT_SIZE; ++i) {
        float ang = FT8_TWO_PI * (float)i / (float)FT8_SIN_LUT_SIZE;
        d->sin_lut[i] = k->dsp.fast_sinf(ang);
    }
    for (unsigned n = 0; n < FT4_NFFT; ++n)
        d->ft4_hann_win[n] = 0.5f * (1.0f - k->dsp.fast_cosf(FT8_TWO_PI * n / (FT4_NFFT - 1u)));
    init_gfsk_pulse(d->gfsk_pulse, 2.0f);
    init_gfsk_pulse(d->ft4_gfsk_pulse, 1.0f);
    return d;
}

void ft8_dsp_begin_slot(struct ft8_dsp_ctx *d, uint32_t locator, enum ft8_mode mode)
{
    if (!d) return;
    __atomic_store_n(&d->local_grid, locator, __ATOMIC_RELEASE);
    __atomic_store_n(&d->requested_mode, mode, __ATOMIC_RELEASE);
    __atomic_store_n(&d->slot_ready_flag, 0u, __ATOMIC_RELEASE);
    __atomic_add_fetch(&d->rx_reset_req, 1u, __ATOMIC_ACQ_REL);
}

size_t ft8_dsp_push_pcm(struct ft8_dsp_ctx *d, const int16_t *pcm, size_t count, int *new_block)
{
    if (new_block) *new_block = 0;
    if (!d || !pcm || !count)
        return 0u;

    uint32_t req = __atomic_load_n(&d->rx_reset_req, __ATOMIC_ACQUIRE);
    if (req != d->rx_reset_ack) {
        __atomic_store_n(&d->pcm_len, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&d->proc_blocks, 0u, __ATOMIC_RELEASE);
        d->rx_frozen = 0u;
        d->rx_mode = __atomic_load_n(&d->requested_mode, __ATOMIC_ACQUIRE);
        __atomic_store_n(&d->slot_ready_flag, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&d->rx_reset_ack, req, __ATOMIC_RELEASE);
    }
    if (d->rx_frozen)
        return 0u;

    uint32_t len = d->pcm_len;
    const struct ft8_mode_spec *mode = &ft8_modes[d->rx_mode];
    unsigned cap = d->rx_mode == MODE_FT4 ? mode->period_ms * 8u : FT8_PCM_CAP;
    size_t room = (len < cap) ? (cap - len) : 0u;
    size_t take = (count < room) ? count : room;
    if (take > 0u) {
        fxp_rt_memcpy(d->pcm_ring + len, pcm, take * sizeof(int16_t));
        len += (uint32_t)take;
        __atomic_store_n(&d->pcm_len, len, __ATOMIC_RELEASE);
    }
    uint32_t blk = d->proc_blocks;
    unsigned symbol = mode->symbol_samples;
    unsigned max_blocks = d->rx_mode == MODE_FT4 ? FT4_MAX_BLOCKS : FT8_MAX_BLOCKS;
    while (blk < max_blocks) {
        uint32_t need = blk * symbol + (5u * symbol) / 2u;
        if (len < need)
            break;
        if (d->rx_mode == MODE_FT4)
            compute_ft4_block(d, d->pcm_ring, blk, 1);
        else
            compute_block_fft_core(d, d->pcm_ring, blk,
                                   d->fft_cfg_rx, d->fft_in_rx, d->fft_out_rx, d->wf_mag_rx, 1);
        blk++;
        __atomic_store_n(&d->proc_blocks, blk, __ATOMIC_RELEASE);
        if (new_block) *new_block = 1;
    }
    if (len >= mode->capture_ms * 8u || blk >= max_blocks) {
        d->rx_frozen = 1u;
        __atomic_store_n(&d->slot_ready_flag, 1u, __ATOMIC_RELEASE);
    }
    return take;
}

static uint32_t calc_avail_blocks(uint32_t pcm_len, enum ft8_mode mode)
{
    unsigned symbol = ft8_modes[mode].symbol_samples;
    unsigned first = 5u * symbol / 2u;
    if (pcm_len < first)
        return 0u;
    unsigned max_blocks = mode == MODE_FT4 ? FT4_MAX_BLOCKS : FT8_MAX_BLOCKS;
    uint32_t b = 1u + (pcm_len - first) / symbol;
    return b > max_blocks ? max_blocks : b;
}

static void parse_decoded_fields(const struct ft8_dsp_ctx *d,
                                 const ftx_message_offsets_t *offs, struct ft8_rx_row *row)
{
    char tok[3][14];
    fxp_rt_memset(tok, 0, sizeof(tok));
    for (int i = 0; i < 3; ++i) {
        if (offs->offsets[i] < 0)
            break;
        int start = offs->offsets[i];
        int j = 0;
        while (row->text[start + j] && row->text[start + j] != ' ' && j < 13) {
            tok[i][j] = row->text[start + j];
            j++;
        }
        tok[i][j] = '\0';
    }
    row->is_cq = (fxp_rt_strcmp(tok[0], "CQ") == 0) ? 1u : 0u;
    if (offs->types[0] == FTX_FIELD_TOKEN_WITH_ARG && tok[0][0] == 'C' && tok[0][1] == 'Q')
        row->is_cq = 1u;

    const char *rcp = NULL;
    const char *snd = NULL;
    const char *grd = NULL;
    if (row->is_cq) {
        snd = tok[1][0] ? tok[1] : tok[0];
        if (offs->types[1] == FTX_FIELD_TOKEN && tok[2][0])
            snd = tok[2];
        if (offs->types[2] == FTX_FIELD_GRID)
            grd = tok[2];
    } else if (offs->types[0] == FTX_FIELD_CALL) {
        rcp = tok[0];
        if (offs->types[1] == FTX_FIELD_CALL)
            snd = tok[1];
        if (offs->types[2] == FTX_FIELD_GRID)
            grd = tok[2];
    }
    if (rcp)
        row->recipient = (uint8_t)(offs->offsets[0]);
    if (snd && offs->offsets[1] >= 0)
        row->sender = (uint8_t)(row->is_cq ? (tok[2][0] && offs->types[1] == FTX_FIELD_TOKEN ? offs->offsets[2] : offs->offsets[1])
                                           : offs->offsets[1]);
    row->distance_km = FT8_DISTANCE_UNKNOWN;
    if (grd && d->decode_grid) {
        uint32_t rg = ft8_loc_parse(grd);
        if (rg)
            row->distance_km = ft8_loc_distance_km(d->decode_grid, rg);
    }
}

static inline void lut_sincos(const struct ft8_dsp_ctx *d, float phi, float *s_out, float *c_out)
{
    uint32_t idx = (uint32_t)(phi * ((float)FT8_SIN_LUT_SIZE / FT8_TWO_PI) + 0.5f) & FT8_SIN_LUT_MASK;
    *s_out = d->sin_lut[idx];
    *c_out = d->sin_lut[(idx + (FT8_SIN_LUT_SIZE >> 2)) & FT8_SIN_LUT_MASK];
}

static float costas_corr_energy(const struct ft8_dsp_ctx *d, const uint8_t tones[FT8_TX_SYMBOLS],
                                float f0_hz, int32_t t0_samp)
{
    static const uint8_t costas_blk[3] = { 0u, 36u, 72u };
    float total = 0.0f;
    for (int m = 0; m < 3; ++m) {
        for (int k = 0; k < 7; ++k) {
            uint32_t sym = costas_blk[m] + (uint32_t)k;
            int32_t s_start = t0_samp + (int32_t)(sym * FT8_SYMBOL_SAMPLES);
            float f_hz = f0_hz + (float)tones[sym] * 6.25f;
            float w4 = 4.0f * FT8_TWO_PI * f_hz / (float)FT8_SAMPLE_RATE;
            float ci = 0.0f, sq = 0.0f;
            float cw = d->k->dsp.fast_cosf(w4);
            float sw = d->k->dsp.fast_sinf(w4);
            float c = 1.0f, s = 0.0f;
            for (uint32_t n = 0u; n < FT8_SYMBOL_SAMPLES; n += 4u) {
                int32_t idx = s_start + (int32_t)n;
                if (idx >= 0 && (uint32_t)idx < d->sealed_len) {
                    float x = (float)d->pcm_work[idx];
                    ci += x * c;
                    sq += x * s;
                }
                float nc = c * cw - s * sw;
                s = s * cw + c * sw;
                c = nc;
            }
            total += ci * ci + sq * sq;
        }
    }
    return total;
}

static inline float eval_gfsk_freq(const struct ft8_dsp_ctx *d, const uint8_t tones[FT8_TX_SYMBOLS],
                                   float base_f, int sym, uint32_t s)
{
    if (s < 320u) {
        float f_inst = base_f + (float)tones[sym] * 6.25f * gfsk_pulse_sym(d, FT8_SYMBOL_SAMPLES + s);
        if (sym > 0)
            f_inst += (float)tones[sym - 1] * 6.25f * gfsk_pulse_sym(d, 2u * FT8_SYMBOL_SAMPLES + s);
        return f_inst;
    }
    if (s >= 960u) {
        float f_inst = base_f + (float)tones[sym] * 6.25f * gfsk_pulse_sym(d, FT8_SYMBOL_SAMPLES + s);
        if (sym + 1 < (int)FT8_TX_SYMBOLS)
            f_inst += (float)tones[sym + 1] * 6.25f * gfsk_pulse_sym(d, s);
        return f_inst;
    }
    return base_f + (float)tones[sym] * 6.25f;
}

static void subtract_candidate_from_work(struct ft8_dsp_ctx *d, const ftx_message_t *msg,
                                         float f0_nom, int32_t t0_nom)
{
    uint8_t tones[FT8_TX_SYMBOLS];
    ft8_encode(msg->payload, tones);

    /* Coarse-to-fine local refinement so residual |df| <= 0.25 Hz, |dt| <= 2.5 ms */
    float best_f = f0_nom;
    int32_t best_t = t0_nom;
    float best_e = costas_corr_energy(d, tones, best_f, best_t);

    static const float df_coarse[3] = { -1.5f, 0.0f, 1.5f };
    static const int32_t dt_coarse[3] = { -160, 0, 160 };
    for (int fi = 0; fi < 3; ++fi) {
        for (int ti = 0; ti < 3; ++ti) {
            if (fi == 1 && ti == 1) continue;
            float cf = f0_nom + df_coarse[fi];
            int32_t ct = t0_nom + dt_coarse[ti];
            float e = costas_corr_energy(d, tones, cf, ct);
            if (e > best_e) {
                best_e = e;
                best_f = cf;
                best_t = ct;
            }
        }
    }

    float f_mid = best_f;
    int32_t t_mid = best_t;
    static const float df_fine[3] = { -0.5f, 0.0f, 0.5f };
    static const int32_t dt_fine[3] = { -40, 0, 40 };
    for (int fi = 0; fi < 3; ++fi) {
        for (int ti = 0; ti < 3; ++ti) {
            if (fi == 1 && ti == 1) continue;
            float cf = f_mid + df_fine[fi];
            int32_t ct = t_mid + dt_fine[ti];
            float e = costas_corr_energy(d, tones, cf, ct);
            if (e > best_e) {
                best_e = e;
                best_f = cf;
                best_t = ct;
            }
        }
    }

    /* 4-symbol segmented coherent projection & subtraction (avoids global phase slip) */
    const float phase_per_hz = FT8_TWO_PI / (float)FT8_SAMPLE_RATE;
    float phi = 0.0f;

    for (int seg_start = 0; seg_start < (int)FT8_TX_SYMBOLS; seg_start += FT8_SUB_SEG_SYMS) {
        int seg_end = seg_start + FT8_SUB_SEG_SYMS;
        if (seg_end > (int)FT8_TX_SYMBOLS)
            seg_end = (int)FT8_TX_SYMBOLS;

        float phi_seg = phi;
        float sc = 0.0f, cc = 0.0f, sqq = 0.0f, xc = 0.0f, xs = 0.0f;

        for (int sym = seg_start; sym < seg_end; ++sym) {
            int32_t sym_base = best_t + sym * (int32_t)FT8_SYMBOL_SAMPLES;
            for (uint32_t s = 0u; s < FT8_SYMBOL_SAMPLES; ++s) {
                phi += eval_gfsk_freq(d, tones, best_f, sym, s) * phase_per_hz;
                if (phi >= FT8_TWO_PI) phi -= FT8_TWO_PI;
                int32_t idx = sym_base + (int32_t)s;
                if (idx >= 0 && (uint32_t)idx < d->sealed_len) {
                    float sv, c;
                    lut_sincos(d, phi, &sv, &c);
                    float x = (float)d->pcm_work[idx];
                    xc += x * c;
                    xs += x * sv;
                    cc += c * c;
                    sqq += sv * sv;
                    sc += c * sv;
                }
            }
        }

        float det = cc * sqq - sc * sc;
        if (det <= 1.0f)
            continue;
        float A = (xc * sqq - xs * sc) / det;
        float B = (xs * cc - xc * sc) / det;

        phi = phi_seg;
        for (int sym = seg_start; sym < seg_end; ++sym) {
            int32_t sym_base = best_t + sym * (int32_t)FT8_SYMBOL_SAMPLES;
            for (uint32_t s = 0u; s < FT8_SYMBOL_SAMPLES; ++s) {
                phi += eval_gfsk_freq(d, tones, best_f, sym, s) * phase_per_hz;
                if (phi >= FT8_TWO_PI) phi -= FT8_TWO_PI;
                int32_t idx = sym_base + (int32_t)s;
                if (idx >= 0 && (uint32_t)idx < d->sealed_len) {
                    float sv, c;
                    lut_sincos(d, phi, &sv, &c);
                    float sub = A * c + B * sv;
                    int32_t v = (int32_t)d->pcm_work[idx] - (int32_t)(sub + (sub >= 0.0f ? 0.5f : -0.5f));
                    if (v < -32768) v = -32768;
                    if (v > 32767) v = 32767;
                    d->pcm_work[idx] = (int16_t)v;
                }
            }
        }
    }
}

static void init_wf_struct(struct ft8_dsp_ctx *d, ftx_waterfall_t *wf)
{
    int ft4 = d->work_mode == MODE_FT4;
    wf->protocol     = ft4 ? FTX_PROTOCOL_FT4 : FTX_PROTOCOL_FT8;
    wf->max_blocks   = ft4 ? FT4_MAX_BLOCKS : FT8_MAX_BLOCKS;
    wf->num_blocks   = (int)d->work_num_blocks;
    wf->num_bins     = ft4 ? FT4_NUM_BINS : FT8_NUM_BINS;
    wf->time_osr     = (int)FT8_TIME_OSR;
    wf->freq_osr     = (int)FT8_FREQ_OSR;
    wf->block_stride = (int)(FT8_TIME_OSR * FT8_FREQ_OSR) * wf->num_bins;
    wf->mag          = d->wf_mag_work;
}

int ft8_dsp_slot_ready(const struct ft8_dsp_ctx *d)
{
    return d && __atomic_load_n(&d->rx_reset_req, __ATOMIC_ACQUIRE) ==
                __atomic_load_n(&d->rx_reset_ack, __ATOMIC_ACQUIRE) &&
                __atomic_load_n(&d->slot_ready_flag, __ATOMIC_ACQUIRE);
}

int ft8_dsp_prepare_decode(struct ft8_dsp_ctx *d, uint8_t parity)
{
    if (!d)
        return -1;
    __atomic_store_n(&d->slot_ready_flag, 0u, __ATOMIC_RELEASE);
    if (__atomic_load_n(&d->worker_busy, __ATOMIC_ACQUIRE))
        return -1;

    enum ft8_mode mode = d->rx_mode;
    const struct ft8_mode_spec *spec = &ft8_modes[mode];
    uint32_t snap_len = ft8_dsp_samples(d);
    if (snap_len < (unsigned)spec->symbols * spec->symbol_samples)
        return -1;
    if (snap_len > FT8_PCM_CAP)
        snap_len = FT8_PCM_CAP;

    uint32_t total_blocks = calc_avail_blocks(snap_len, mode);
    uint32_t snap_blocks = __atomic_load_n(&d->proc_blocks, __ATOMIC_ACQUIRE);
    if (snap_blocks > total_blocks)
        snap_blocks = total_blocks;

    fxp_rt_memcpy(d->pcm_work, d->pcm_ring, snap_len * sizeof(int16_t));
    if (snap_blocks > 0u)
        fxp_rt_memcpy(d->wf_mag_work, d->wf_mag_rx,
                      (size_t)snap_blocks * 4u * (mode == MODE_FT4 ? FT4_NUM_BINS : FT8_NUM_BINS));

    d->work_mode = (uint8_t)mode;
    d->sealed_len = snap_len;
    d->work_num_blocks = total_blocks;
    d->snap_blocks = snap_blocks;
    d->pending_parity = parity;
    d->decode_grid = __atomic_load_n(&d->local_grid, __ATOMIC_ACQUIRE);
    d->result_count = 0u;
    d->ingested_count = 0u;
    d->slot_first_ingest = 1u;
    __atomic_store_n(&d->results_ready, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&d->worker_busy, 1u, __ATOMIC_RELEASE);
    return 0;
}

void ft8_dsp_run_decode(struct ft8_dsp_ctx *d, const volatile int *stop_req)
{
    if (!d)
        return;

    /* Finish any trailing RX FFT blocks not yet computed */
    for (uint32_t blk = d->snap_blocks; blk < d->work_num_blocks; ++blk) {
        if (stop_req && __atomic_load_n(stop_req, __ATOMIC_ACQUIRE))
            goto done;
        if (d->work_mode == MODE_FT4)
            compute_ft4_block(d, d->pcm_work, blk, 0);
        else
            compute_block_fft_core(d, d->pcm_work, blk,
                                   d->fft_cfg_work, d->fft_in_work, d->fft_out_work, d->wf_mag_work, 0);
        if ((blk & 7u) == 7u)
            d->k->rtos.yield();
    }

    ftx_waterfall_t wf;
    init_wf_struct(d, &wf);
    const struct ft8_mode_spec *mode = &ft8_modes[d->work_mode];
    float tone_spacing = (float)FT8_SAMPLE_RATE / mode->symbol_samples;
    int first_bin = d->work_mode == MODE_FT4 ? FT4_MIN_BIN : FT8_MIN_BIN;

    for (uint8_t pass = 0u; pass < 2u; ++pass) {
        if (stop_req && __atomic_load_n(stop_req, __ATOMIC_ACQUIRE))
            break;
        if (d->result_count >= FT8_MAX_RESULTS)
            break;

        int num_cands = d->work_mode == MODE_JS8 ? js8_find_candidates(&wf, FT8_CANDIDATES, d->cands)
                                                : ftx_find_candidates(&wf, FT8_CANDIDATES, d->cands, 10);
        if (num_cands <= 0)
            break;

        d->k->rtos.yield();

        int pass_decoded = 0;
        uint16_t sub_count = 0u;

        for (int ci = 0; ci < num_cands && d->result_count < FT8_MAX_RESULTS; ++ci) {
            if (stop_req && __atomic_load_n(stop_req, __ATOMIC_ACQUIRE))
                goto done;
            if ((ci & 7) == 7)
                d->k->rtos.yield();

            const ftx_candidate_t *cand = &d->cands[ci];
            float f0_hz = (first_bin + cand->freq_offset + 0.5f * (float)cand->freq_sub) * tone_spacing;
            if (f0_hz < 200.0f || f0_hz > 2950.0f)
                continue;

            ftx_message_t msg;
            ftx_message_offsets_t offs;
            char text[FT8_MESSAGE_CHARS] = {0};
            uint8_t js8_payload[11];
            uint16_t hash;
            if (d->work_mode == MODE_JS8) {
                if (!js8_decode_candidate(&wf, cand, js8_payload, &hash))
                    continue;
            } else {
                ftx_decode_status_t status = {0};
                ftx_message_init(&msg);
                if (!ftx_decode_candidate(&wf, cand, 20, &msg, &status))
                    continue;
                hash = msg.hash;
            }

            bool dup = false;
            for (uint16_t s = 0u; s < d->result_count; ++s) {
                if (d->seen_hashes[s] == hash) {
                    dup = true;
                    break;
                }
            }
            if (dup)
                continue;
            if (d->work_mode == MODE_JS8) {
                if (!js8_unpack_frame(js8_payload, d->k, text, sizeof(text)))
                    continue;
            } else if (ftx_message_decode(&msg, &d->hash_if, text, &offs) != FTX_MESSAGE_RC_OK || !text[0]) {
                continue;
            }

            d->seen_hashes[d->result_count] = hash;
            struct ft8_rx_row *row = &d->results[d->result_count];
            fxp_rt_memset(row, 0, sizeof(*row));
            fxp_rt_strlcpy(row->text, text, sizeof(row->text));
            row->frequency_hz = (uint16_t)(f0_hz + 0.5f);

            int snr = (cand->score / 2) - 26;
            if (snr < -28) snr = -28;
            if (snr > 40) snr = 40;
            row->snr_db = (int8_t)snr;

            int32_t t0_samp = (cand->time_offset * 2 + cand->time_sub) * (mode->symbol_samples / 2);
            int dt_ms = t0_samp / 8 - mode->signal_ms;
            row->offset_ms = (int16_t)dt_ms;
            row->dt_ms = (int16_t)dt_ms;
            row->slot_parity = d->pending_parity;

            if (d->work_mode == MODE_JS8)
                row->distance_km = FT8_DISTANCE_UNKNOWN;
            else
                parse_decoded_fields(d, &offs, row);
            d->result_count++;
            pass_decoded++;

            if (d->work_mode == MODE_FT8 && pass == 0u && sub_count < FT8_MAX_RESULTS) {
                struct ft8_sub_item *si = &d->sub_q[sub_count++];
                si->msg = msg;
                si->f0_hz = f0_hz;
                si->t0_samp = t0_samp;
            }
        }

        if (d->result_count > d->ingested_count) {
            d->results_parity = d->pending_parity;
            __atomic_store_n(&d->results_ready, 1u, __ATOMIC_RELEASE);
        }

        if (pass != 0u || pass_decoded == 0 || d->result_count >= FT8_MAX_RESULTS || sub_count == 0u)
            break;

        for (uint16_t si = 0u; si < sub_count; ++si) {
            if (stop_req && __atomic_load_n(stop_req, __ATOMIC_ACQUIRE))
                goto done;
            subtract_candidate_from_work(d, &d->sub_q[si].msg, d->sub_q[si].f0_hz, d->sub_q[si].t0_samp);
            d->k->rtos.yield();
        }

        for (uint32_t blk = 0u; blk < d->work_num_blocks; ++blk) {
            if (stop_req && __atomic_load_n(stop_req, __ATOMIC_ACQUIRE))
                goto done;
            compute_block_fft_core(d, d->pcm_work, blk,
                                   d->fft_cfg_work, d->fft_in_work, d->fft_out_work, d->wf_mag_work, 0);
            if ((blk & 7u) == 7u)
                d->k->rtos.yield();
        }
    }

done:
    __atomic_store_n(&d->worker_busy, 0u, __ATOMIC_RELEASE);
}

int ft8_dsp_worker_busy(const struct ft8_dsp_ctx *d)
{
    return d ? (int)__atomic_load_n(&d->worker_busy, __ATOMIC_ACQUIRE) : 0;
}

void ft8_dsp_clear_results(struct ft8_dsp_ctx *d)
{
    __atomic_store_n(&d->results_ready, 0u, __ATOMIC_RELEASE);
}

size_t ft8_dsp_take_decoded(struct ft8_dsp_ctx *d, struct ft8_rx_row *out, size_t cap,
                            uint8_t *out_parity, int *out_is_first_batch)
{
    if (!d || !__atomic_load_n(&d->results_ready, __ATOMIC_ACQUIRE))
        return 0u;
    size_t avail = (d->result_count > d->ingested_count)
                 ? (size_t)(d->result_count - d->ingested_count) : 0u;
    size_t n = (avail < cap) ? avail : cap;
    if (out && n > 0u)
        fxp_rt_memcpy(out, d->results + d->ingested_count, n * sizeof(struct ft8_rx_row));
    if (out_parity)
        *out_parity = d->results_parity;
    if (out_is_first_batch)
        *out_is_first_batch = (int)d->slot_first_ingest;
    if (n > 0u)
        d->slot_first_ingest = 0u;
    d->ingested_count = (uint16_t)(d->ingested_count + n);
    if (d->ingested_count >= d->result_count)
        __atomic_store_n(&d->results_ready, 0u, __ATOMIC_RELEASE);
    return n;
}

unsigned ft8_dsp_samples(const struct ft8_dsp_ctx *d)
{
    if (!d) return 0u;
    if (__atomic_load_n(&d->rx_reset_req, __ATOMIC_ACQUIRE) !=
        __atomic_load_n(&d->rx_reset_ack, __ATOMIC_ACQUIRE))
        return 0u;
    return (unsigned)__atomic_load_n(&d->pcm_len, __ATOMIC_ACQUIRE);
}

int ft8_dsp_tx_encode(enum ft8_mode mode, const char *text, int free_text, uint8_t *tones)
{
    ftx_message_t msg;
    ftx_message_init(&msg);
    if (!text || !text[0] || !tones || mode == MODE_JS8)
        return -1;
    ftx_message_rc_t rc = free_text ? ftx_message_encode_free(&msg, text)
                                    : ftx_message_encode(&msg, g_hash_ctx ? &g_hash_ctx->hash_if : NULL, text);
    if (rc != FTX_MESSAGE_RC_OK)
        return -1;
    if (mode == MODE_FT4)
        ft4_encode(msg.payload, tones);
    else
        ft8_encode(msg.payload, tones);
    return 0;
}

int ft8_dsp_tx_start(struct ft8_dsp_ctx *d, enum ft8_mode mode, const uint8_t *tones, unsigned freq_hz)
{
    if (!d || !tones)
        return -1;
    fxp_rt_memcpy(d->tx_tones, tones, ft8_modes[mode].symbols);
    d->tx_mode = (uint8_t)mode;
    d->tx_pos = 0u;
    d->tx_freq_hz = (float)freq_hz;
    d->tx_phase = 0.0f;
    return 0;
}

size_t ft8_dsp_tx_next(struct ft8_dsp_ctx *d, int16_t *pcm, size_t cap)
{
    if (!d || !pcm || !cap)
        return 0u;
    const struct ft8_mode_spec *mode = &ft8_modes[d->tx_mode];
    unsigned sps = mode->symbol_samples;
    unsigned samples = sps * mode->symbols;
    if (d->tx_pos >= samples)
        return 0u;
    size_t rem = samples - d->tx_pos;
    size_t n = (cap < rem) ? cap : rem;
    const float k_phase = FT8_TWO_PI / (float)FT8_SAMPLE_RATE;

    for (size_t i = 0u; i < n; ++i) {
        uint32_t pos = d->tx_pos++;
        int sym = (int)(pos / sps);
        uint32_t s = pos % sps;
        float f_inst = d->tx_freq_hz;
        if (d->tx_mode == MODE_JS8)
            f_inst += (float)d->tx_tones[sym] * 6.25f;
        for (int k = -1; d->tx_mode != MODE_JS8 && k <= 1; ++k) {
            int j = sym + k;
            if (j >= 0 && j < mode->symbols) {
                uint32_t off = (uint32_t)((1 - k) * (int)sps + (int)s);
                if (d->tx_mode == MODE_FT4) {
                    uint32_t mirrored = off <= FT4_SPS * 3u / 2u ? off : 3u * FT4_SPS - off;
                    /* FT4 pulse table has the same phase resolution in symbols as FT8. */
                    uint32_t idx = mirrored * 5u / 12u;
                    uint32_t frac = mirrored * 5u % 12u;
                    float pulse = d->ft4_gfsk_pulse[idx];
                    if (idx < FT8_GF_HALF)
                        pulse += (d->ft4_gfsk_pulse[idx + 1u] - pulse) * ((float)frac / 12.0f);
                    f_inst += (float)d->tx_tones[j] * ((float)FT8_SAMPLE_RATE / FT4_SPS) * pulse;
                } else {
                    f_inst += (float)d->tx_tones[j] * 6.25f * gfsk_pulse_sym(d, off);
                }
            }
        }
        d->tx_phase += f_inst * k_phase;
        if (d->tx_phase > FT8_TWO_PI)
            d->tx_phase -= FT8_TWO_PI;
        float env = 1.0f;
        if (d->tx_mode == MODE_FT4) {
            if (pos < sps)
                env = 0.5f * (1.0f - d->k->dsp.fast_cosf(FT8_PI * pos / sps));
            else if (pos >= samples - sps)
                env = 0.5f * (1.0f - d->k->dsp.fast_cosf(FT8_PI * (samples - 1u - pos) / sps));
        } else {
            if (pos < 80u) env = (float)pos / 80.0f;
            else if (pos + 80u > samples) env = (float)(samples - pos) / 80.0f;
        }
        int32_t v = (int32_t)(24000.0f * env * d->k->dsp.fast_sinf(d->tx_phase));
        pcm[i] = (int16_t)v;
    }
    return n;
}

int ft8_dsp_tx_done(const struct ft8_dsp_ctx *d)
{
    return !d || d->tx_pos >= (unsigned)ft8_modes[d->tx_mode].symbol_samples * ft8_modes[d->tx_mode].symbols;
}

/* ---- Compact Maidenhead Locator Geometry ---- */

uint32_t ft8_loc_parse(const char *text)
{
    if (!text) return 0u;
    char c[4];
    for (int i = 0; i < 4; ++i) {
        if (!text[i]) return 0u;
        char ch = text[i];
        if (ch >= 'a' && ch <= 'z') ch = (char)(ch - ('a' - 'A'));
        c[i] = ch;
    }
    if (c[0] < 'A' || c[0] > 'R' || c[1] < 'A' || c[1] > 'R' ||
        c[2] < '0' || c[2] > '9' || c[3] < '0' || c[3] > '9')
        return 0u;
    return ((uint32_t)(uint8_t)c[0] << 24) | ((uint32_t)(uint8_t)c[1] << 16) |
           ((uint32_t)(uint8_t)c[2] << 8)  | (uint32_t)(uint8_t)c[3];
}

uint32_t ft8_loc_from_coords(int32_t lat_e6, int32_t lon_e6)
{
    int32_t lon = lon_e6 + 180000000;
    int32_t lat = lat_e6 + 90000000;
    if (lon < 0) lon = 0;
    if (lat < 0) lat = 0;
    uint32_t f_lon = (uint32_t)lon / 20000000u;
    uint32_t f_lat = (uint32_t)lat / 10000000u;
    if (f_lon > 17u) f_lon = 17u;
    if (f_lat > 17u) f_lat = 17u;
    uint32_t s_lon = ((uint32_t)lon % 20000000u) / 2000000u;
    uint32_t s_lat = ((uint32_t)lat % 10000000u) / 1000000u;
    return (('A' + f_lon) << 24) | (('A' + f_lat) << 16) | (('0' + s_lon) << 8) | ('0' + s_lat);
}

void ft8_loc_format(uint32_t grid, char out[7])
{
    if (!out) return;
    if (!grid) { out[0] = '\0'; return; }
    out[0] = (char)((grid >> 24) & 0xFFu);
    out[1] = (char)((grid >> 16) & 0xFFu);
    out[2] = (char)((grid >> 8)  & 0xFFu);
    out[3] = (char)(grid & 0xFFu);
    out[4] = '\0';
}

uint16_t ft8_loc_distance_km(uint32_t g1, uint32_t g2)
{
    if (!g1 || !g2 || !g_hash_ctx) return FT8_DISTANCE_UNKNOWN;
    const float deg2rad = FT8_PI / 180.0f;
    float lon1 = -180.0f + (float)(((g1 >> 24) & 0xFFu) - 'A') * 20.0f + (float)(((g1 >> 8) & 0xFFu) - '0') * 2.0f + 1.0f;
    float lat1 = -90.0f  + (float)(((g1 >> 16) & 0xFFu) - 'A') * 10.0f + (float)((g1 & 0xFFu) - '0') + 0.5f;
    float lon2 = -180.0f + (float)(((g2 >> 24) & 0xFFu) - 'A') * 20.0f + (float)(((g2 >> 8) & 0xFFu) - '0') * 2.0f + 1.0f;
    float lat2 = -90.0f  + (float)(((g2 >> 16) & 0xFFu) - 'A') * 10.0f + (float)((g2 & 0xFFu) - '0') + 0.5f;
    float dlat = (lat2 - lat1) * deg2rad * 0.5f;
    float dlon = (lon2 - lon1) * deg2rad * 0.5f;
    const struct fxp_v2_ctx *k = g_hash_ctx->k;
    float sdlat = k->dsp.fast_sinf(dlat);
    float sdlon = k->dsp.fast_sinf(dlon);
    float a = sdlat * sdlat + k->dsp.fast_cosf(lat1 * deg2rad) * k->dsp.fast_cosf(lat2 * deg2rad) * sdlon * sdlon;
    if (a < 0.0f) a = 0.0f;
    if (a > 1.0f) a = 1.0f;
    float sqa = 0.5f * (a + 1.0f);
    if (a > 0.0f) {
        sqa = a;
        for (int i = 0; i < 6; ++i) sqa = 0.5f * (sqa + a / (sqa > 1e-9f ? sqa : 1e-9f));
    }
    float s1ma = 1.0f - a;
    float sqb = 0.5f;
    if (s1ma > 0.0f) {
        sqb = s1ma;
        for (int i = 0; i < 6; ++i) sqb = 0.5f * (sqb + s1ma / (sqb > 1e-9f ? sqb : 1e-9f));
    }
    float c = 2.0f * k->dsp.fast_atan2f(sqa, sqb);
    return (uint16_t)(6371.0f * c + 0.5f);
}
