/* SPDX-License-Identifier: MIT */
/* Deep FT8 decoder for the FTX-1 (Cortex-A9 + NEON): WSJT-X "-d 3" recipe
 * (sync8 + ft8b + decode174_91 + order-2 pruned OSD + QSO AP 1..6 + a7 + subtractft8)
 * engineered for low stack (<1 KiB/frame), low RAM (~430 KiB), and high speed. */
#include "ft8_deep.h"
#include <ft8/constants.h>
#include <ft8/crc.h>
#include <ft8/encode.h>
#include <ft8/message.h>

#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#define FT8_USE_NEON 1
#else
#define FT8_USE_NEON 0
#endif

#define TWO_PI 6.28318530717959f
#define BAUD   6.25f

#ifdef FT8_SIM_TEST
#define FT8_TRACE(...) ft8_sim_trace(__VA_ARGS__)
static uint32_t deep_stat[8];
#define DEEP_STAT(i) (++deep_stat[i])
void ft8_sim_deep_stat_impl(int *out)
{
    for (unsigned i = 0; i < 8; ++i) out[i] = (int)deep_stat[i];
    fxp_rt_memset(deep_stat, 0, sizeof(deep_stat));
}
static int DEEP_DBG_SYND, DEEP_DBG_NCHECK;
#define DEEP_DBG_RESET() (DEEP_DBG_SYND = 0, DEEP_DBG_NCHECK = 0)
#else
#define FT8_TRACE(...) ((void)0)
#define DEEP_STAT(i) ((void)0)
#define DEEP_DBG_RESET() ((void)0)
#endif

enum {
    FS = FT8_SAMPLE_RATE,
    /* Channelizer geometry (8 kHz -> 125 Hz, 20 samples/symbol). */
    BLK = 16384,
    BLK_CPLX = BLK / 2,
    BLK_HOP = 13312,
    BLK_OUT = 256,
    BLK_KEEP = 24,
    BLK_VALID = 208,
    MAX_BLOCKS = 8,
    SPEC_LO_BIN = 307,                  /* 150.0 Hz */
    SPEC_HI_BIN = 6225,                 /* 3039.6 Hz */
    SPEC_BINS = SPEC_HI_BIN - SPEC_LO_BIN + 1,
    CH_RATE = 125,
    SPS = 20,
    CH_PREROLL = 325,                   /* 2.6 s before t=0 */
    CH_CAP = CH_PREROLL + 15 * CH_RATE + 8 * BLK_VALID,
    SLICE = 256,
    TAPER = 32,
    /* Waterfall geometry: 80 ms steps, 3.125 Hz bins. */
    WF_MIN_BIN = 64,                    /* 200 Hz */
    WF_FREQS = 883,                     /* candidate tones 0 .. 2956 Hz */
    WF_EXTENT = WF_FREQS + 14,
    WF_LAG_MIN = -12,
    WF_LAG_MAX = 36,
    WF_NEAR_SPAN = 23,
    WF_WINDOW_MS = 80,
    WF_TIME_OSR = 2,
    WF_FREQ_OSR = 2,
    WF_MIN_F_IDX = 64,
    /* Decoder gates (aligned with WSJT-X ft8b / decode174_91 / osd174_91). */
    HITS_GATE = 7,                      /* WSJT-X ft8b: bail out when nsync <= 6 */
    HITS_COHERENT = 9,                  /* enable nsym=2,3 coherent LLR passes */
    HITS_AP = 9,                        /* enable CQ/MyCall AP passes on weak DX */
    HITS_RETRY = 10,                    /* neighboring +/-0.5 Hz / +/-8 ms retry */
    BP_ITERS = 30,
    BP_OSD_SKIP_NCHECK = 42,            /* skip OSD on hopeless non-QSO noise */
    OSD_NT = 40,
    OSD_NTHETA = 14,                    /* WSJT-X ndeep=2: order-1 unpruned, order-2 pruned */
    MAX_HARD_ERRORS = 36,               /* WSJT-X ft8b.f90:422 false-decode guard */
    WORDS64 = 3,                        /* 3 * 64 = 192 >= 174 */
    EDGES = 581,
    QSO_AP_WIN_HZ = 50,                 /* +/-50 Hz priority & full QSO AP window */
    /* Fast decimated subtraction (100 Hz gain tracking, +/-60 ms raised-cosine = WSJT-X 117 ms). */
    SUB_DEC = 80,                       /* 10 ms block at 8 kHz */
    SUB_STEP = 64,                      /* 8 ms timing peak-up step (= 1 ch sample) */
    SUB_H_BLK = 6,                      /* 13-tap raised-cosine at 100 Hz (+/-60 ms, 120 ms total) */
    SUB_WIN_LEN = 2 * SUB_H_BLK + 1,
    TX_SPS = FT8_SYMBOL_SAMPLES,
    FRAME = FT8_TX_SYMBOLS * TX_SPS,    /* 101,120 samples */
    SUB_NBLK = FRAME / SUB_DEC,         /* 632 blocks */
    GAIN_CAP = SUB_NBLK + 2,
    NRAMP = TX_SPS / 8,
    PULSE_CAP = 3 * TX_SPS,
    EDGE_CAP = 1800,
    /* Cross-slot a7 memory (previous same-parity slot, 30s ago). */
    A7_CAP = 32,
};

struct deep_cand {
    float f, x, s;
    uint8_t prio;
};

struct a7_entry {
    float freq_hz;
    int32_t start_sample;
    char call1[14];
    char call2[14];
    char grid4[6];
    uint8_t active;
    uint8_t matched;
};

struct deep_cand_scratch {
    float near_max[WF_FREQS], full_max[WF_FREQS];
    int8_t near_lag[WF_FREQS], full_lag[WF_FREQS];
    float acc_e[WF_FREQS], acc_t[WF_FREQS];
    float acc_e_bc[WF_FREQS], acc_t_bc[WF_FREQS];
    float row[WF_EXTENT], sorted[WF_FREQS];
    struct deep_cand cands[EDGE_CAP];
    uint16_t taken_key[FT8_DEEP_MAX_CANDS];
};

struct deep_sub_scratch {
    float blk_re[3][SUB_NBLK];
    float blk_im[3][SUB_NBLK];
    float blk_den[3][SUB_NBLK];
};

_Static_assert(sizeof(struct deep_cand_scratch) <= BLK * sizeof(float),
               "deep_cand_scratch must fit inside fft_buf");
_Static_assert(sizeof(struct deep_sub_scratch) <= BLK * sizeof(float),
               "deep_sub_scratch must fit inside fft_buf");

struct ft8_deep {
    const int16_t *pcm;
    uint32_t length;
    uint32_t nblocks;

    int16_t *spec;                      /* [MAX_BLOCKS][SPEC_BINS] interleaved I,Q */
    float inv_scale[MAX_BLOCKS];
    float *fft_buf;                     /* BLK floats (64 KiB, shared with cand/sub scratch) */
    int16_t *tw_c, *tw_s;               /* Q15 twiddles, 8192-pt complex FFT */
    int16_t *rtw_c, *rtw_s;             /* Q15 real-FFT unpack twiddles (SPEC_BINS) */
    int16_t *itw_c, *itw_s;             /* Q15 twiddles, 256-pt complex IFFT */
    float taper[TAPER];
    float tone_ref[8][11][SPS * 2];     /* e^(-j2*pi*(tone*6.25+delf)*n/125) */
    float ref_cur[8][SPS * 2];          /* active demod reference (off stack) */
    float ref_f_off;                    /* current ref_cur frequency offset (Hz) */
    float slice_re[SLICE], slice_im[SLICE]; /* extract_channel scratch (off stack) */
    float *channel;

    /* Demodulation, BP & OSD scratch (all off stack -> <1 KiB stack frames). */
    float cs[FT8_NN][8 * 2];
    float llr[FTX_LDPC_N], llr_ap[FTX_LDPC_N];
    float bmet_tmp[FTX_LDPC_N];
    float s2_tmp[512];
    float prod_tmp[FTX_LDPC_M];
    float t_tmp[EDGES];
    uint8_t nz_tmp[FTX_LDPC_M];
    float tov[EDGES];
    uint16_t edge_check[EDGES], edge_bit[EDGES];
    uint16_t bit_edges[FTX_LDPC_N][3];
    uint8_t rows[FTX_LDPC_M];
    float zsave[2][FTX_LDPC_N];
    float zn[FTX_LDPC_N], zsum[FTX_LDPC_N];
    uint8_t cw[FTX_LDPC_N];
    uint8_t apmask[FTX_LDPC_N];

    /* 64-bit packed OSD tables & scratch. */
    uint64_t gen[FTX_LDPC_K][WORDS64];
    uint64_t g[FTX_LDPC_K][WORDS64];
    uint64_t p40[FTX_LDPC_K];
    uint16_t order_tmp[FTX_LDPC_N];
    uint16_t cols[FTX_LDPC_N];
    uint8_t apmask_col[FTX_LDPC_N];
    float rel[FTX_LDPC_N];
    uint64_t c0[WORDS64];

    /* QSO-aware AP configuration & cross-slot a7 history. */
    uint16_t qso_rx_hz;
    uint16_t qso_tx_hz;
    uint8_t qso_stage;
    uint8_t has_my_ap;
    uint8_t has_dx_ap;
    uint8_t ap_my_bits[29];
    uint8_t ap_dx_bits[29];
    struct a7_entry a7_prev[2][A7_CAP];
    struct a7_entry a7_curr[2][A7_CAP];
    uint8_t a7_prev_cnt[2];
    uint8_t a7_curr_cnt[2];

    /* Fast decimated subtraction tables. */
    const float *sin_lut;
    uint32_t sin_lut_mask;
    float sub_win[SUB_WIN_LEN];
    float pulse[PULSE_CAP];
    float *gain;                        /* complex gain every SUB_DEC samples */
};

/* WSJT-X exact AP bit templates (ft8b.f90:39-46). */
static const uint8_t k_ap_cq[29] = {
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,0
};
static const uint8_t k_ap_rrr[19] = {
    0,1,1,1,1,1,1,0,1,0,0,1,0,0,1,0,0,0,1
};
static const uint8_t k_ap_73[19] = {
    0,1,1,1,1,1,1,0,1,0,0,1,0,1,0,0,0,0,1
};
static const uint8_t k_ap_rr73[19] = {
    0,1,1,1,1,1,1,0,1,0,0,1,0,0,1,1,0,0,1
};

static inline float fmaxf(float a, float b) { return a > b ? a : b; }
static inline float fabsf_fast(float x) { return x < 0.0f ? -x : x; }
static inline int iround(float x) { return (int)(x >= 0.0f ? x + 0.5f : x - 0.5f); }

/* Accurate sine/cosine for one-time table generation (range reduction + Taylor). */
static void sincos_precise(float x, float *c, float *s)
{
    const float pi = 3.14159265358979f, half = 1.57079632679490f;
    while (x > pi) x -= TWO_PI;
    while (x < -pi) x += TWO_PI;
    float neg_cos = 1.0f;
    if (x > half) { x = pi - x; neg_cos = -1.0f; }
    else if (x < -half) { x = -pi - x; neg_cos = -1.0f; }
    float x2 = x * x;
    float sn = x * (1.0f + x2 * (-1.0f / 6.0f + x2 * (1.0f / 120.0f + x2 * (-1.0f / 5040.0f + x2 * (1.0f / 362880.0f)))));
    float cs = 1.0f + x2 * (-0.5f + x2 * (1.0f / 24.0f + x2 * (-1.0f / 720.0f + x2 * (1.0f / 40320.0f + x2 * (-1.0f / 3628800.0f)))));
    *c = neg_cos * cs;
    *s = sn;
}

static inline float deep_sqrtf(float x)
{
    if (x <= 0.0f)
        return 0.0f;
#if defined(__ARM_FP)
    float r;
    __asm__("vsqrt.f32 %0, %1" : "=t"(r) : "t"(x));
    return r;
#else
    union { float f; uint32_t u; } v;
    v.f = x;
    v.u = (v.u >> 1) + 0x1fbd1df5u;
    float r = v.f;
    r = 0.5f * (r + x / r);
    r = 0.5f * (r + x / r);
    r = 0.5f * (r + x / r);
    r = 0.5f * (r + x / r);
    return r;
#endif
}

static inline float lut_sin(const struct ft8_deep *d, float x)
{
    float p = (x + 402.12385966f) * ((float)(d->sin_lut_mask + 1u) / TWO_PI);
    uint32_t whole = (uint32_t)p;
    float frac = p - (float)whole;
    float a = d->sin_lut[whole & d->sin_lut_mask];
    float b = d->sin_lut[(whole + 1u) & d->sin_lut_mask];
    return a + (b - a) * frac;
}

static inline float lut_cos(const struct ft8_deep *d, float x)
{
    return lut_sin(d, x + TWO_PI * 0.25f);
}

static float erf_approx(float x)
{
    float sgn = x < 0.0f ? -1.0f : 1.0f;
    float ax = x < 0.0f ? -x : x;
    float t = 1.0f / (1.0f + 0.3275911f * ax);
    float u = ax * ax, e = 0.0f;
    if (u < 28.0f) {
        float r = 1.0f - u * (1.0f / 256.0f);
        for (int i = 0; i < 8; ++i) r *= r;
        e = r;
    }
    return sgn * (1.0f - (((((1.061405429f * t - 1.453152027f) * t + 1.421413741f) * t - 0.284496736f) * t + 0.254829592f) * t) * e);
}

/* ---- FFTs (NEON-accelerated on Cortex-A9) ---------------------------------- */

static void fft_cpx(float *re, float *im, unsigned n, const int16_t *tw_c, const int16_t *tw_s, int inverse)
{
    unsigned bits = 0;
    while ((1u << bits) < n) ++bits;
    for (unsigned i = 0; i < n; ++i) {
        unsigned r = 0;
        for (unsigned b = 0; b < bits; ++b) r = (r << 1) | ((i >> b) & 1u);
        if (r > i) {
            float t = re[i]; re[i] = re[r]; re[r] = t;
            t = im[i]; im[i] = im[r]; im[r] = t;
        }
    }
    const float sc_r = 1.0f / 32768.0f;
    const float sc_i = (inverse ? -1.0f : 1.0f) / 32768.0f;
    for (unsigned len = 2; len <= n; len <<= 1u) {
        unsigned half = len >> 1, step = n / len;
        if (half == 1u) {
            for (unsigned base = 0; base < n; base += 2u) {
                float vr = re[base + 1u], vi = im[base + 1u];
                re[base + 1u] = re[base] - vr;
                im[base + 1u] = im[base] - vi;
                re[base] += vr;
                im[base] += vi;
            }
            continue;
        }
        for (unsigned base = 0; base < n; base += len) {
            unsigned j = 0;
#if FT8_USE_NEON
            const float32x4_t v_scr = vdupq_n_f32(sc_r);
            const float32x4_t v_sci = vdupq_n_f32(sc_i);
            for (; j + 4u <= half; j += 4u) {
                unsigned t0 = j * step;
                float wr_a[4] = { (float)tw_c[t0], (float)tw_c[t0 + step],
                                  (float)tw_c[t0 + 2u * step], (float)tw_c[t0 + 3u * step] };
                float wi_a[4] = { (float)tw_s[t0], (float)tw_s[t0 + step],
                                  (float)tw_s[t0 + 2u * step], (float)tw_s[t0 + 3u * step] };
                float32x4_t wr = vmulq_f32(vld1q_f32(wr_a), v_scr);
                float32x4_t wi = vmulq_f32(vld1q_f32(wi_a), v_sci);
                unsigned a = base + j, b = a + half;
                float32x4_t ar = vld1q_f32(re + a), ai = vld1q_f32(im + a);
                float32x4_t br = vld1q_f32(re + b), bi = vld1q_f32(im + b);
                float32x4_t vr = vmlsq_f32(vmulq_f32(br, wr), bi, wi);
                float32x4_t vi = vmlaq_f32(vmulq_f32(br, wi), bi, wr);
                vst1q_f32(re + a, vaddq_f32(ar, vr));
                vst1q_f32(im + a, vaddq_f32(ai, vi));
                vst1q_f32(re + b, vsubq_f32(ar, vr));
                vst1q_f32(im + b, vsubq_f32(ai, vi));
            }
#endif
            for (; j < half; ++j) {
                unsigned t = j * step;
                float wr = (float)tw_c[t] * sc_r;
                float wi = (float)tw_s[t] * sc_i;
                unsigned a = base + j, b = a + half;
                float xr = re[b], xi = im[b];
                float vr = xr * wr - xi * wi, vi = xr * wi + xi * wr;
                re[b] = re[a] - vr;
                im[b] = im[a] - vi;
                re[a] += vr;
                im[a] += vi;
            }
        }
    }
}

static void fft_real_16k(struct ft8_deep *d, const int16_t *src, uint32_t count)
{
    float *zr = d->fft_buf, *zi = d->fft_buf + BLK_CPLX;
    uint32_t pairs = count / 2u < BLK_CPLX ? count / 2u : BLK_CPLX;
    for (uint32_t k = 0; k < BLK_CPLX; ++k) {
        zr[k] = k < pairs ? (float)src[2u * k] : 0.0f;
        zi[k] = k < pairs ? (float)src[2u * k + 1u] : 0.0f;
    }
    fft_cpx(zr, zi, BLK_CPLX, d->tw_c, d->tw_s, 0);
    /* Unpack using precomputed Q15 twiddles (zero runtime sincos calls). */
    const float sc = 1.0f / 32767.0f;
    for (uint32_t k = SPEC_LO_BIN; k <= SPEC_HI_BIN; ++k) {
        uint32_t k1 = (BLK_CPLX - k) & (BLK_CPLX - 1u);
        if (k > BLK_CPLX / 2u && k1 >= SPEC_LO_BIN)
            continue;
        float zkr = zr[k], zki = zi[k], z1r = zr[k1], z1i = zi[k1];
        for (int pass = 0; pass < 2; ++pass) {
            uint32_t b = pass ? k1 : k;
            float ar, ai, br, bi;
            if (pass) { ar = z1r; ai = z1i; br = zkr; bi = zki; }
            else { ar = zkr; ai = zki; br = z1r; bi = z1i; }
            float er = 0.5f * (ar + br), ei = 0.5f * (ai - bi);
            float fr = 0.5f * (ar - br), fi = 0.5f * (ai + bi);
            uint32_t ti = b - SPEC_LO_BIN;
            float c = (float)d->rtw_c[ti] * sc;
            float s = (float)d->rtw_s[ti] * sc;
            zr[b] = er + (c * fi - s * fr);
            zi[b] = ei - (c * fr + s * fi);
            if (k1 == k || k1 < SPEC_LO_BIN || k1 > SPEC_HI_BIN)
                break;
        }
    }
}

/* ---- one-time tables ------------------------------------------------------- */

static void init_tables(struct ft8_deep *d)
{
    for (unsigned k = 0; k < BLK_CPLX / 2; ++k) {
        float c, s;
        sincos_precise(TWO_PI * (float)k / (float)BLK_CPLX, &c, &s);
        d->tw_c[k] = (int16_t)iround(32767.0f * c);
        d->tw_s[k] = (int16_t)iround(-32767.0f * s);
    }
    for (unsigned b = SPEC_LO_BIN; b <= SPEC_HI_BIN; ++b) {
        float c, s;
        sincos_precise(TWO_PI * (float)b / (float)BLK, &c, &s);
        d->rtw_c[b - SPEC_LO_BIN] = (int16_t)iround(32767.0f * c);
        d->rtw_s[b - SPEC_LO_BIN] = (int16_t)iround(32767.0f * s);
    }
    for (unsigned k = 0; k < SLICE / 2; ++k) {
        float c, s;
        sincos_precise(TWO_PI * (float)k / (float)SLICE, &c, &s);
        d->itw_c[k] = (int16_t)iround(32767.0f * c);
        d->itw_s[k] = (int16_t)iround(-32767.0f * s);
    }
    for (unsigned j = 0; j < TAPER; ++j)
        d->taper[j] = 0.5f * (1.0f - lut_cos(d, TWO_PI * (float)j / (2.0f * TAPER)));
    for (unsigned t = 0; t < 8; ++t)
        for (unsigned j = 0; j < 11; ++j) {
            float delf = 0.5f * (float)((int)j - 5);
            for (unsigned n = 0; n < SPS; ++n) {
                float c, s;
                sincos_precise(TWO_PI * (BAUD * (float)t + delf) * (float)n / (float)CH_RATE, &c, &s);
                d->tone_ref[t][j][2u * n] = c;
                d->tone_ref[t][j][2u * n + 1u] = -s;
            }
        }
    /* 17-tap raised-cosine LPF at 50 Hz (SUB_DEC=160 -> +/-160 ms, matches WSJT-X +/-167 ms). */
    float sumw = 0.0f;
    for (unsigned j = 0; j < SUB_WIN_LEN; ++j) {
        float x = 1.57079632679490f * (float)((int)j - (int)SUB_H_BLK) / (float)(SUB_H_BLK + 1);
        float c = lut_cos(d, x);
        d->sub_win[j] = c * c;
        sumw += d->sub_win[j];
    }
    for (unsigned j = 0; j < SUB_WIN_LEN; ++j)
        d->sub_win[j] /= sumw;
    /* GFSK frequency pulse over [0, 3) symbols, bt = 2 (WSJT-X gfsk_pulse). */
    const float cp = 10.67312867f;
    for (unsigned i = 0; i < PULSE_CAP; ++i) {
        float t = ((float)i - 1.5f * (float)TX_SPS) / (float)TX_SPS;
        d->pulse[i] = 0.5f * (erf_approx(cp * (t + 0.5f)) - erf_approx(cp * (t - 0.5f)));
    }
}

static void init_generator(struct ft8_deep *d)
{
    for (unsigned r = 0; r < FTX_LDPC_K; ++r) {
        d->gen[r][r >> 6] = 1ull << (r & 63u);
        for (unsigned c = 0; c < FTX_LDPC_M; ++c)
            if (kFTX_LDPC_generator[c][r / 8u] & (0x80u >> (r % 8u))) {
                unsigned p = FTX_LDPC_K + c;
                d->gen[r][p >> 6] |= 1ull << (p & 63u);
            }
    }
}

static void init_edges(struct ft8_deep *d)
{
    unsigned e = 0;
    for (unsigned b = 0; b < FTX_LDPC_N; ++b)
        d->bit_edges[b][0] = d->bit_edges[b][1] = d->bit_edges[b][2] = 0xffffu;
    for (unsigned m = 0; m < FTX_LDPC_M; ++m) {
        d->rows[m] = kFTX_LDPC_Num_rows[m];
        for (unsigned j = 0; j < d->rows[m]; ++j, ++e) {
            unsigned bit = kFTX_LDPC_Nm[m][j] - 1u;
            unsigned slot = 0;
            while (slot < 3u && d->bit_edges[bit][slot] != 0xffffu) ++slot;
            d->edge_check[e] = (uint16_t)m;
            d->edge_bit[e] = (uint16_t)bit;
            d->bit_edges[bit][slot] = (uint16_t)e;
        }
    }
}

struct ft8_deep *ft8_deep_create(const float *sin_lut, uint32_t sin_lut_size)
{
    /* Allocate in descending contiguous size order (185K -> 64K -> 36K -> 30.5K -> 1.5K)
     * so bulk_pool packs cleanly across real hardware MAIN_VRAM + EXTRA_VRAM without fragmentation. */
    int16_t *spec = (int16_t *)ft8_mem_alloc_bulk((size_t)MAX_BLOCKS * SPEC_BINS * 2u * sizeof(int16_t), 16u);
    float *fft_buf = (float *)ft8_mem_alloc_bulk(BLK * sizeof(float), 16u);
    struct ft8_deep *d = (struct ft8_deep *)ft8_mem_alloc_bulk(sizeof(*d), 16u);
    if (!spec || !fft_buf || !d) return NULL;
    fxp_rt_memset(d, 0, sizeof(*d));
    d->spec = spec;
    d->fft_buf = fft_buf;
    d->sin_lut = sin_lut;
    d->sin_lut_mask = sin_lut_size - 1u;
    d->channel = (float *)ft8_mem_alloc_bulk(CH_CAP * 2u * sizeof(float), 16u);
    d->gain = (float *)ft8_mem_alloc_bulk((size_t)GAIN_CAP * 2u * sizeof(float), 16u);
    d->rtw_c = (int16_t *)ft8_mem_alloc_fast(SPEC_BINS * sizeof(int16_t), 16u);
    d->rtw_s = (int16_t *)ft8_mem_alloc_fast(SPEC_BINS * sizeof(int16_t), 16u);
    d->tw_c = (int16_t *)ft8_mem_alloc_fast((BLK_CPLX / 2) * sizeof(int16_t), 16u);
    d->tw_s = (int16_t *)ft8_mem_alloc_fast((BLK_CPLX / 2) * sizeof(int16_t), 16u);
    d->itw_c = (int16_t *)ft8_mem_alloc_fast((SLICE / 2) * sizeof(int16_t), 16u);
    d->itw_s = (int16_t *)ft8_mem_alloc_fast((SLICE / 2) * sizeof(int16_t), 16u);
    if (!d->channel || !d->gain || !d->rtw_c || !d->rtw_s ||
        !d->tw_c || !d->tw_s || !d->itw_c || !d->itw_s)
        return NULL;
    init_tables(d);
    init_generator(d);
    init_edges(d);
    return d;
}

float *ft8_deep_fft_scratch(struct ft8_deep *deep)
{
    return deep ? deep->fft_buf : NULL;
}

static int encode_call_29bits(const char *call1, const char *call2, uint8_t out_c1[29], uint8_t out_c2[29])
{
    if (!call1 || !call1[0] || fxp_rt_strcmp(call1, "N0CALL") == 0)
        return 0;
    const char *c2 = (call2 && call2[0] && fxp_rt_strcmp(call2, "N0CALL") != 0) ? call2 : "K1JT";
    char buf[40];
    fxp_rt_snprintf(buf, sizeof(buf), "%s %s R-10", call1, c2);
    ftx_message_t msg;
    fxp_rt_memset(&msg, 0, sizeof(msg));
    if (ftx_message_encode(&msg, NULL, buf) != FTX_MESSAGE_RC_OK)
        return 0;
    /* Verify standard message i3 == 1 (bits 74..76 == 0,0,1). */
    uint8_t i3 = (uint8_t)(((msg.payload[9] >> 3) & 7u));
    if (i3 != 1u)
        return 0;
    if (out_c1)
        for (unsigned i = 0; i < 29u; ++i)
            out_c1[i] = (msg.payload[i / 8u] >> (7u - i % 8u)) & 1u;
    if (out_c2)
        for (unsigned i = 0; i < 29u; ++i) {
            unsigned b = 29u + i;
            out_c2[i] = (msg.payload[b / 8u] >> (7u - b % 8u)) & 1u;
        }
    return 1;
}

void ft8_deep_set_qso(struct ft8_deep *d, const struct ft8_deep_qso_ctx *qso)
{
    if (!d)
        return;
    d->qso_rx_hz = qso ? qso->rx_hz : 0u;
    d->qso_tx_hz = qso ? qso->tx_hz : 0u;
    d->qso_stage = qso ? qso->qso_stage : 0u;
    d->has_my_ap = 0u;
    d->has_dx_ap = 0u;
    if (qso) {
        uint8_t p = qso->parity & 1u;
        /* Promote previous current-slot a7 list into prev for this parity when starting a new slot. */
        fxp_rt_memcpy(d->a7_prev[p], d->a7_curr[p], sizeof(d->a7_prev[p]));
        d->a7_prev_cnt[p] = d->a7_curr_cnt[p];
        d->a7_curr_cnt[p] = 0u;
        for (unsigned i = 0; i < d->a7_prev_cnt[p]; ++i)
            d->a7_prev[p][i].matched = 0u;
        if (qso->my_call[0] && fxp_rt_strcmp(qso->my_call, "N0CALL") != 0) {
            if (qso->dx_call[0] && fxp_rt_strcmp(qso->dx_call, "N0CALL") != 0) {
                if (encode_call_29bits(qso->my_call, qso->dx_call, d->ap_my_bits, d->ap_dx_bits)) {
                    d->has_my_ap = 1u;
                    d->has_dx_ap = 1u;
                }
            }
            if (!d->has_my_ap && encode_call_29bits(qso->my_call, NULL, d->ap_my_bits, NULL))
                d->has_my_ap = 1u;
        }
    }
}

static inline int is_near_qso(const struct ft8_deep *d, float freq_hz)
{
    if (d->qso_rx_hz && fabsf_fast(freq_hz - (float)d->qso_rx_hz) <= (float)QSO_AP_WIN_HZ)
        return 1;
    if (d->qso_tx_hz && fabsf_fast(freq_hz - (float)d->qso_tx_hz) <= (float)QSO_AP_WIN_HZ)
        return 1;
    return 0;
}

/* ---- channelizer ----------------------------------------------------------- */

void ft8_deep_begin(struct ft8_deep *d, const int16_t *pcm, uint32_t length)
{
    d->pcm = pcm;
    d->length = length;
    uint32_t nb = length > BLK ? (length - BLK + BLK_HOP - 1u) / BLK_HOP + 2u : 1u;
    d->nblocks = nb < MAX_BLOCKS ? nb : MAX_BLOCKS;
    for (uint32_t b = 0; b < d->nblocks; ++b) {
        uint32_t start = b * BLK_HOP;
        fft_real_16k(d, pcm + start, length > start ? length - start : 0u);
        float *zr = d->fft_buf, *zi = d->fft_buf + BLK_CPLX;
        float peak2 = 1.0f;
        for (uint32_t k = SPEC_LO_BIN; k <= SPEC_HI_BIN; ++k) {
            float p2 = zr[k] * zr[k] + zi[k] * zi[k];
            if (p2 > peak2) peak2 = p2;
        }
        float scale = 30000.0f / deep_sqrtf(peak2);
        int16_t *dst = d->spec + (size_t)b * SPEC_BINS * 2u;
        for (uint32_t k = SPEC_LO_BIN; k <= SPEC_HI_BIN; ++k) {
            dst[2u * (k - SPEC_LO_BIN)] = (int16_t)iround(zr[k] * scale);
            dst[2u * (k - SPEC_LO_BIN) + 1u] = (int16_t)iround(zi[k] * scale);
        }
        d->inv_scale[b] = 1.0f / scale;
    }
}

const int16_t *ft8_deep_pcm(struct ft8_deep *d) { return d ? d->pcm : NULL; }
uint32_t ft8_deep_len(struct ft8_deep *d) { return d ? d->length : 0u; }

static void extract_channel(struct ft8_deep *d, float f0)
{
    const float df = (float)FS / (float)BLK;
    int center = iround((f0 + 3.5f * BAUD) / df);
    int lo = center - SLICE / 2;
    int cb0 = iround(f0 / df);
    unsigned shift = (unsigned)(lo - cb0) & (SLICE - 1u);
    fxp_rt_memset(d->channel, 0, CH_CAP * 2u * sizeof(float));
    float *re = d->slice_re, *im = d->slice_im;
    for (uint32_t b = 0; b < d->nblocks; ++b) {
        const int16_t *sp = d->spec + (size_t)b * SPEC_BINS * 2u;
        int idx = lo - SPEC_LO_BIN;
        float sc = d->inv_scale[b];
        fxp_rt_memset(re, 0, SLICE * sizeof(float));
        fxp_rt_memset(im, 0, SLICE * sizeof(float));
        for (unsigned j = 0; j < SLICE; ++j) {
            int bin = idx + (int)j;
            if (bin < 0 || bin >= (int)SPEC_BINS)
                continue;
            float taper = j < TAPER ? d->taper[j] : (j >= SLICE - TAPER ? d->taper[SLICE - 1u - j] : 1.0f);
            float st = sc * taper;
            unsigned out = (j + shift) & (SLICE - 1u);
            re[out] = (float)sp[2u * bin] * st;
            im[out] = (float)sp[2u * bin + 1u] * st;
        }
        fft_cpx(re, im, SLICE, d->itw_c, d->itw_s, 1);
        /* Remove block-start carrier phase so symbols crossing block joins stay coherent. */
        uint32_t turns = ((uint32_t)cb0 * (b * BLK_HOP)) & (BLK - 1u);
        float pc, ps;
        sincos_precise(-TWO_PI * (float)turns / (float)BLK, &pc, &ps);
        float *dst = d->channel + 2u * (CH_PREROLL + b * BLK_VALID + BLK_KEEP);
        for (unsigned k = BLK_KEEP; k < BLK_KEEP + BLK_VALID; ++k) {
            float r = re[k], q = im[k];
            dst[2u * (k - BLK_KEEP)] = r * pc - q * ps;
            dst[2u * (k - BLK_KEEP) + 1u] = r * ps + q * pc;
        }
    }
}

/* ---- coarse candidates (WSJT-X sync8: 7-tone sum + max(abc, bc) + QSO prio) ---- */

static float pwr_lut[256];
static int pwr_ready = 0;

static void wf_row(const uint8_t *wf, int step, float *row)
{
    uint32_t blk = (uint32_t)(step >> 1), sub = (uint32_t)(step & 1u);
    const uint8_t *base = wf + (size_t)(blk * WF_TIME_OSR + sub) * WF_FREQ_OSR * FT8_NUM_BINS;
    for (unsigned i = 0; i < WF_EXTENT; ++i) {
        unsigned b = WF_MIN_BIN + i, k = (b - WF_MIN_F_IDX) / 2u, fsub = (b - WF_MIN_F_IDX) & 1u;
        row[i] = pwr_lut[base[fsub * FT8_NUM_BINS + k]];
    }
}

static void shell_sort(float *v, unsigned n)
{
    for (unsigned gap = n / 2u; gap; gap >>= 1u)
        for (unsigned i = gap; i < n; ++i) {
            float x = v[i];
            unsigned j = i;
            while (j >= gap && v[j - gap] > x) { v[j] = v[j - gap]; j -= gap; }
            v[j] = x;
        }
}

int ft8_deep_candidates(struct ft8_deep *d, const uint8_t *wf, uint32_t steps, float sync_min,
                        float frequency_hz[FT8_DEEP_MAX_CANDS], float xdt_s[FT8_DEEP_MAX_CANDS],
                        float sync[FT8_DEEP_MAX_CANDS])
{
    if (!pwr_ready) {
        float v = 1.0e-12f;
        for (unsigned i = 0; i < 256; ++i) { pwr_lut[i] = v; v *= 1.122018454f; }
        pwr_ready = 1;
    }
    if (!wf || steps < 90)
        return 0;
    int w_max = (int)steps - 1 - 72 - 12;
    if (w_max > WF_LAG_MAX) w_max = WF_LAG_MAX;
    if (w_max < WF_LAG_MIN + 2)
        return 0;
    struct deep_cand_scratch *sc = (struct deep_cand_scratch *)d->fft_buf;
    for (unsigned i = 0; i < WF_FREQS; ++i) {
        sc->near_max[i] = 0.0f;
        sc->full_max[i] = 0.0f;
        sc->near_lag[i] = 0;
        sc->full_lag[i] = 0;
    }
    for (int w0 = WF_LAG_MIN; w0 <= w_max; ++w0) {
        fxp_rt_memset(sc->acc_e, 0, WF_FREQS * sizeof(float));
        fxp_rt_memset(sc->acc_t, 0, WF_FREQS * sizeof(float));
        fxp_rt_memset(sc->acc_e_bc, 0, WF_FREQS * sizeof(float));
        fxp_rt_memset(sc->acc_t_bc, 0, WF_FREQS * sizeof(float));
        for (unsigned blk = 0; blk < 3; ++blk)
            for (unsigned n = 0; n < 7; ++n) {
                int w = w0 + 2 * (int)n + 72 * (int)blk;
                if (w < 0 || w >= (int)steps)
                    continue;
                wf_row(wf, w, sc->row);
                unsigned tone = 2u * kFT8_Costas_pattern[n];
                const float *row = sc->row;
                float *e = sc->acc_e, *t = sc->acc_t;
                float *ebc = sc->acc_e_bc, *tbc = sc->acc_t_bc;
                for (unsigned i = 0; i < WF_FREQS; ++i) {
                    /* WSJT-X sync8.f90:66 sums tones 0..6 (7 tones, 6 non-Costas). */
                    float te = row[i + tone];
                    float tt = row[i] + row[i + 2] + row[i + 4] + row[i + 6] +
                               row[i + 8] + row[i + 10] + row[i + 12];
                    e[i] += te;
                    t[i] += tt;
                    if (blk >= 1u) {
                        ebc[i] += te;
                        tbc[i] += tt;
                    }
                }
            }
        int in_near = w0 < WF_LAG_MIN + (int)WF_NEAR_SPAN;
        int8_t lag_idx = (int8_t)(w0 - WF_LAG_MIN);
        for (unsigned i = 0; i < WF_FREQS; ++i) {
            float s_abc = sc->acc_e[i] / fmaxf((sc->acc_t[i] - sc->acc_e[i]) * (1.0f / 6.0f), 1.0e-30f);
            float s_bc = sc->acc_e_bc[i] / fmaxf((sc->acc_t_bc[i] - sc->acc_e_bc[i]) * (1.0f / 6.0f), 1.0e-30f);
            float s = s_abc > s_bc ? s_abc : s_bc;
            if (in_near && s > sc->near_max[i]) { sc->near_max[i] = s; sc->near_lag[i] = lag_idx; }
            if (s > sc->full_max[i]) { sc->full_max[i] = s; sc->full_lag[i] = lag_idx; }
        }
    }
    fxp_rt_memcpy(sc->sorted, sc->near_max, WF_FREQS * sizeof(float));
    shell_sort(sc->sorted, WF_FREQS);
    float base_near = fmaxf(sc->sorted[(WF_FREQS * 2u) / 5u], 1.0e-30f);
    fxp_rt_memcpy(sc->sorted, sc->full_max, WF_FREQS * sizeof(float));
    shell_sort(sc->sorted, WF_FREQS);
    float base_full = fmaxf(sc->sorted[(WF_FREQS * 2u) / 5u], 1.0e-30f);
    unsigned nc = 0;
    for (unsigned i = 0; i < WF_FREQS && nc + 1u < EDGE_CAP; ++i) {
        float f = (float)(WF_MIN_BIN + i) * ((float)FS / (float)FT8_NFFT);
        float sn = sc->near_max[i] / base_near;
        float sf = sc->full_max[i] / base_full;
        uint8_t pr = (uint8_t)is_near_qso(d, f);
        float thr = pr ? (sync_min * 0.85f) : sync_min;
        if (sn >= thr) {
            sc->cands[nc].f = f;
            sc->cands[nc].x = WF_WINDOW_MS * 0.001f * (float)(sc->near_lag[i] + WF_LAG_MIN + 1) - 0.5f;
            sc->cands[nc].s = sn;
            sc->cands[nc].prio = pr;
            ++nc;
        }
        if (sc->full_lag[i] != sc->near_lag[i] && sf >= thr) {
            sc->cands[nc].f = f;
            sc->cands[nc].x = WF_WINDOW_MS * 0.001f * (float)(sc->full_lag[i] + WF_LAG_MIN + 1) - 0.5f;
            sc->cands[nc].s = sf;
            sc->cands[nc].prio = pr;
            ++nc;
        }
    }
    /* Sort: QSO-window candidates first, then strongest sync first. */
    for (unsigned gap = nc / 2u; gap; gap >>= 1u)
        for (unsigned i = gap; i < nc; ++i) {
            struct deep_cand v = sc->cands[i];
            unsigned j = i;
            while (j >= gap &&
                   (sc->cands[j - gap].prio < v.prio ||
                    (sc->cands[j - gap].prio == v.prio && sc->cands[j - gap].s < v.s))) {
                sc->cands[j] = sc->cands[j - gap];
                j -= gap;
            }
            sc->cands[j] = v;
        }
    unsigned kept = 0;
    for (unsigned k = 0; k < nc && kept < FT8_DEEP_MAX_CANDS; ++k) {
        unsigned key = (unsigned)iround(sc->cands[k].f / BAUD) * 128u
                     + (unsigned)(iround((sc->cands[k].x + 0.5f) * 12.5f) + 64);
        int dup = 0;
        for (unsigned j = 0; j < kept && !dup; ++j)
            dup = sc->taken_key[j] == key;
        if (dup)
            continue;
        sc->taken_key[kept] = (uint16_t)key;
        frequency_hz[kept] = sc->cands[k].f;
        xdt_s[kept] = sc->cands[k].x;
        sync[kept] = sc->cands[k].s;
        ++kept;
    }
    return (int)kept;
}

/* ---- fine sync and NEON demodulation --------------------------------------- */

static void select_refs(struct ft8_deep *d, int jf, float frac_hz)
{
    d->ref_f_off = 0.5f * (float)(jf - 5) + frac_hz;
    for (unsigned t = 0; t < 8; ++t) {
        if (frac_hz == 0.0f) {
            fxp_rt_memcpy(d->ref_cur[t], d->tone_ref[t][jf], sizeof(d->ref_cur[t]));
            continue;
        }
        float delf = d->ref_f_off;
        for (unsigned n = 0; n < SPS; ++n) {
            float c, s;
            sincos_precise(TWO_PI * (BAUD * (float)t + delf) * (float)n / (float)CH_RATE, &c, &s);
            d->ref_cur[t][2u * n] = c;
            d->ref_cur[t][2u * n + 1u] = -s;
        }
    }
}

static inline void dot_cpx20(const float *c, const float *r, float *zr_out, float *zi_out)
{
#if FT8_USE_NEON
    float32x4_t acc_r = vdupq_n_f32(0.0f);
    float32x4_t acc_i = vdupq_n_f32(0.0f);
    for (unsigned n = 0; n < SPS; n += 4u) {
        float32x4x2_t cv = vld2q_f32(c + 2u * n);
        float32x4x2_t rv = vld2q_f32(r + 2u * n);
        acc_r = vmlaq_f32(acc_r, cv.val[0], rv.val[0]);
        acc_r = vmlsq_f32(acc_r, cv.val[1], rv.val[1]);
        acc_i = vmlaq_f32(acc_i, cv.val[0], rv.val[1]);
        acc_i = vmlaq_f32(acc_i, cv.val[1], rv.val[0]);
    }
    float32x2_t sr = vadd_f32(vget_low_f32(acc_r), vget_high_f32(acc_r));
    float32x2_t si = vadd_f32(vget_low_f32(acc_i), vget_high_f32(acc_i));
    *zr_out = vget_lane_f32(vpadd_f32(sr, sr), 0);
    *zi_out = vget_lane_f32(vpadd_f32(si, si), 0);
#else
    float zr = 0.0f, zi = 0.0f;
    for (unsigned n = 0; n < SPS; ++n) {
        zr += c[2u * n] * r[2u * n] - c[2u * n + 1u] * r[2u * n + 1u];
        zi += c[2u * n] * r[2u * n + 1u] + c[2u * n + 1u] * r[2u * n];
    }
    *zr_out = zr;
    *zi_out = zi;
#endif
}

static float sync8d(const struct ft8_deep *d, int i0)
{
    float total = 0.0f;
    for (unsigned blk = 0; blk < 3; ++blk)
        for (unsigned i = 0; i < 7; ++i) {
            int base = i0 + SPS * ((int)i + 36 * (int)blk);
            if (base < 0 || base + SPS > (int)CH_CAP)
                continue;
            float zr, zi;
            dot_cpx20(d->channel + 2u * base, d->ref_cur[kFT8_Costas_pattern[i]], &zr, &zi);
            total += zr * zr + zi * zi;
        }
    return total;
}

static void demod_symbols(struct ft8_deep *d, int i0, int sync_only)
{
    const float k_sym_phase = TWO_PI * d->ref_f_off * ((float)SPS / (float)CH_RATE);
    for (unsigned k = 0; k < FT8_NN; ++k) {
        if (sync_only && k % FT8_SYNC_OFFSET >= FT8_LENGTH_SYNC)
            continue;
        int base = i0 + SPS * (int)k;
        float *out = d->cs[k];
        if (base < 0 || base + SPS > (int)CH_CAP) {
            for (unsigned t = 0; t < 16; ++t) out[t] = 0.0f;
            continue;
        }
        /* Derotate inter-symbol carrier phase e^(-j 2*pi * ref_f_off * k * 0.16s) so all 79
         * symbols are phase-coherent for costas_phase_df and nsym=2,3 coherent LLR. */
        float phi = k_sym_phase * (float)k;
        float dc = lut_cos(d, phi);
        float ds = -lut_sin(d, phi);
        const float *c = d->channel + 2u * base;
        for (unsigned tone = 0; tone < 8; ++tone) {
            float zr, zi;
            dot_cpx20(c, d->ref_cur[tone], &zr, &zi);
            out[2u * tone] = zr * dc - zi * ds;
            out[2u * tone + 1u] = zr * ds + zi * dc;
        }
    }
}

static unsigned sync_hits(const float cs[FT8_NN][8 * 2])
{
    unsigned hits = 0;
    for (unsigned blk = 0; blk < 3; ++blk)
        for (unsigned i = 0; i < 7; ++i) {
            const float *a = cs[i + 36u * blk];
            float best = -1.0f;
            unsigned arg = 0;
            for (unsigned t = 0; t < 8; ++t) {
                float p = a[2u * t] * a[2u * t] + a[2u * t + 1u] * a[2u * t + 1u];
                if (p > best) { best = p; arg = t; }
            }
            hits += arg == kFT8_Costas_pattern[i];
        }
    return hits;
}

static float costas_phase_df(const float cs[FT8_NN][8 * 2])
{
    float sr = 0.0f, si = 0.0f;
    for (unsigned blk = 0; blk < 3; ++blk)
        for (unsigned i = 0; i < 6; ++i) {
            unsigned sym = i + 36u * blk, nxt = sym + 1u;
            unsigned ta = kFT8_Costas_pattern[i], tb = kFT8_Costas_pattern[i + 1u];
            float ar = cs[sym][2u * ta], ai = cs[sym][2u * ta + 1u];
            float br = cs[nxt][2u * tb], bi = cs[nxt][2u * tb + 1u];
            float ma = deep_sqrtf(ar * ar + ai * ai), mb = deep_sqrtf(br * br + bi * bi);
            if (ma <= 0.0f || mb <= 0.0f)
                continue;
            sr += (br * ar + bi * ai) / (ma * mb);
            si += (bi * ar - br * ai) / (ma * mb);
        }
    return K->dsp.fast_atan2f(si, sr) / (TWO_PI * (float)SPS / (float)CH_RATE);
}

static inline float parabolic(float y0, float y1, float y2)
{
    float den = y0 - 2.0f * y1 + y2;
    return den < 0.0f ? 0.5f * (y0 - y2) / den : 0.0f;
}

/* ---- LLR, BP, 64-bit Order-2 Pruned OSD & False-Decode Guards -------------- */

static void build_llr(struct ft8_deep *d, float *llr, unsigned nsym)
{
    float *bmet = d->bmet_tmp;
    float *s2 = d->s2_tmp;
    unsigned k = 0;
    float sum = 0.0f, sum2 = 0.0f;
    for (unsigned half = 0; half < 2; ++half) {
        for (unsigned start = 0; start < FT8_ND / 2u; start += nsym) {
            unsigned n = FT8_ND / 2u - start < nsym ? FT8_ND / 2u - start : nsym;
            unsigned count = 1u << (3u * n);
            unsigned ks = half * 29u + start;
            for (unsigned pattern = 0; pattern < count; ++pattern) {
                float sr = 0.0f, si = 0.0f;
                for (unsigned j = 0; j < n; ++j) {
                    unsigned value = (pattern >> (3u * (n - 1u - j))) & 7u;
                    const float *c = d->cs[7u + ks + j + (ks + j >= 29u ? 7u : 0u)];
                    unsigned g = 2u * kFT8_Gray_map[value];
                    sr += c[g];
                    si += c[g + 1u];
                }
                s2[pattern] = deep_sqrtf(sr * sr + si * si);
            }
            for (unsigned b = 0; b < 3u * n; ++b) {
                float p1 = 0.0f, p0 = 0.0f;
                unsigned bit_pos = 3u * n - 1u - b;
                for (unsigned pattern = 0; pattern < count; ++pattern) {
                    float v = s2[pattern];
                    if ((pattern >> bit_pos) & 1u) { if (v > p1) p1 = v; }
                    else { if (v > p0) p0 = v; }
                }
                float diff = p1 - p0;
                bmet[3u * k + b] = diff;
                sum += diff;
                sum2 += diff * diff;
            }
            k += n;
        }
    }
    float mean = sum / (float)FTX_LDPC_N;
    float var = sum2 / (float)FTX_LDPC_N - mean * mean;
    float gain = var > 1.0e-12f ? 2.83f / deep_sqrtf(var) : 0.0f;
    for (unsigned i = 0; i < FTX_LDPC_N; ++i)
        llr[i] = bmet[i] * gain;
}

static void build_llr_norm(struct ft8_deep *d, float *llr)
{
    float *bmet = d->bmet_tmp;
    unsigned k = 0;
    float sum = 0.0f, sum2 = 0.0f;
    for (unsigned half = 0; half < 2; ++half) {
        for (unsigned j = 0; j < FT8_ND / 2u; ++j) {
            const float *c = d->cs[7u + half * 36u + j];
            float p1[3] = { 0.0f, 0.0f, 0.0f }, p0[3] = { 0.0f, 0.0f, 0.0f };
            for (unsigned v = 0; v < 8; ++v) {
                unsigned g = 2u * kFT8_Gray_map[v];
                float m = deep_sqrtf(c[g] * c[g] + c[g + 1u] * c[g + 1u]);
                for (unsigned b = 0; b < 3; ++b) {
                    if ((v >> (2u - b)) & 1u) { if (m > p1[b]) p1[b] = m; }
                    else { if (m > p0[b]) p0[b] = m; }
                }
            }
            for (unsigned b = 0; b < 3; ++b) {
                float den = fmaxf(p1[b], p0[b]);
                float v = den > 0.0f ? (p1[b] - p0[b]) / den : 0.0f;
                bmet[3u * k + b] = v;
                sum += v;
                sum2 += v * v;
            }
            ++k;
        }
    }
    float mean = sum / (float)FTX_LDPC_N;
    float var = sum2 / (float)FTX_LDPC_N - mean * mean;
    float gain = var > 1.0e-12f ? 2.83f / deep_sqrtf(var) : 0.0f;
    for (unsigned i = 0; i < FTX_LDPC_N; ++i)
        llr[i] = (bmet[i] - mean) * gain;
}

static unsigned parity_errors(const struct ft8_deep *d, const uint8_t *cw)
{
    unsigned bad = 0;
    for (unsigned m = 0; m < FTX_LDPC_M; ++m) {
        unsigned x = 0;
        for (unsigned j = 0; j < d->rows[m]; ++j)
            x ^= cw[kFTX_LDPC_Nm[m][j] - 1u];
        bad += x;
    }
    return bad;
}

static inline float fast_tanh(float x)
{
    if (x < -4.97f) return -1.0f;
    if (x > 4.97f) return 1.0f;
    float x2 = x * x;
    return x * (945.0f + x2 * (105.0f + x2)) / (945.0f + x2 * (420.0f + 15.0f * x2));
}

static inline float fast_atanh(float x)
{
    if (x > 0.999999f) x = 0.999999f;
    if (x < -0.999999f) x = -0.999999f;
    float x2 = x * x;
    return x * (945.0f + x2 * (-735.0f + 64.0f * x2)) / (945.0f + x2 * (-1050.0f + 225.0f * x2));
}

static int belief_propagation(struct ft8_deep *d, const float *llr, const uint8_t *apmask,
                              unsigned *ncheck_out, unsigned *min_ncheck_out)
{
    float *prod = d->prod_tmp;
    float *t = d->t_tmp;
    uint8_t *nz = d->nz_tmp;
    for (unsigned e = 0; e < EDGES; ++e) d->tov[e] = 0.0f;
    for (unsigned b = 0; b < FTX_LDPC_N; ++b) d->zsum[b] = 0.0f;
    unsigned ncnt = 0, nclast = 0, ncheck = FTX_LDPC_M, min_nc = FTX_LDPC_M;
    for (unsigned iter = 0; iter <= BP_ITERS; ++iter) {
        for (unsigned b = 0; b < FTX_LDPC_N; ++b) {
            float z;
            if (apmask && apmask[b]) {
                z = llr[b];
            } else {
                const uint16_t *ed = d->bit_edges[b];
                z = llr[b] + d->tov[ed[0]] + d->tov[ed[1]] + d->tov[ed[2]];
            }
            d->zn[b] = z;
            d->zsum[b] += z;
            d->cw[b] = z > 0.0f;
        }
        if (iter >= 1u && iter <= 2u)
            fxp_rt_memcpy(d->zsave[iter - 1u], d->zsum, sizeof(d->zsum));
        ncheck = parity_errors(d, d->cw);
        if (ncheck < min_nc) min_nc = ncheck;
        if (ncheck == 0u || iter == BP_ITERS)
            break;
        if (iter > 0u) {
            ncnt = ncheck < nclast ? 0u : ncnt + 1u;
            if (ncnt >= 5u && iter >= 10u && ncheck > 15u)
                break;
        }
        nclast = ncheck;
        for (unsigned e = 0; e < EDGES; ++e)
            t[e] = fast_tanh(-0.5f * (d->zn[d->edge_bit[e]] - d->tov[e]));
        for (unsigned m = 0; m < FTX_LDPC_M; ++m) { prod[m] = 1.0f; nz[m] = 0u; }
        for (unsigned e = 0; e < EDGES; ++e) {
            unsigned m = d->edge_check[e];
            if (t[e] == 0.0f) ++nz[m];
            else prod[m] *= t[e];
        }
        for (unsigned e = 0; e < EDGES; ++e) {
            unsigned m = d->edge_check[e];
            float tmn = nz[m] > 1u ? 0.0f : (t[e] == 0.0f ? prod[m] : prod[m] / t[e]);
            d->tov[e] = 2.0f * fast_atanh(-tmn);
        }
    }
    *ncheck_out = ncheck;
    if (min_ncheck_out) *min_ncheck_out = min_nc;
    return ncheck == 0u;
}

static inline unsigned word_bit64(const uint64_t *w, unsigned p)
{
    return (unsigned)((w[p >> 6] >> (p & 63u)) & 1ull);
}

static inline void words_xor64(uint64_t *dst, const uint64_t *src)
{
    dst[0] ^= src[0];
    dst[1] ^= src[1];
    dst[2] ^= src[2];
}

static inline float parity_distance64(const uint64_t *e, const float *rel)
{
    float dist = 0.0f;
    /* Parity positions are p = 91 .. 173 (bits in e[1] bit 27..63 and e[2] bit 0..45). */
    uint64_t w1 = e[1] & (~0ull << 27);
    while (w1) {
        unsigned bit = (unsigned)__builtin_ctzll(w1);
        dist += rel[64u + bit];
        w1 &= w1 - 1ull;
    }
    uint64_t w2 = e[2] & ((1ull << 46) - 1ull);
    while (w2) {
        unsigned bit = (unsigned)__builtin_ctzll(w2);
        dist += rel[128u + bit];
        w2 &= w2 - 1ull;
    }
    return dist;
}

/* WSJT-X osd174_91 (ndeep=2: nord=1, npre1=1, nt=40, ntheta=10) -> full pruned order-2 OSD
 * using 3x64-bit packed rows, hardware popcount/ctz, and strict apmask locking. */
static int osd_decode(struct ft8_deep *d, const float *llr, const uint8_t *apmask, int osd_order, uint8_t *cw_out)
{
    uint16_t *order = d->order_tmp;
    for (unsigned i = 0; i < FTX_LDPC_N; ++i) {
        order[i] = (uint16_t)i;
        d->rel[i] = fabsf_fast(llr[i]);
    }
    for (unsigned gap = FTX_LDPC_N / 2u; gap; gap >>= 1u)
        for (unsigned i = gap; i < FTX_LDPC_N; ++i) {
            uint16_t x = order[i];
            unsigned j = i;
            while (j >= gap && d->rel[order[j - gap]] < d->rel[x]) { order[j] = order[j - gap]; j -= gap; }
            order[j] = x;
        }
    for (unsigned p = 0; p < FTX_LDPC_N; ++p) d->cols[p] = order[p];
    for (unsigned r = 0; r < FTX_LDPC_K; ++r) {
        d->g[r][0] = d->g[r][1] = d->g[r][2] = 0ull;
        for (unsigned p = 0; p < FTX_LDPC_N; ++p)
            if (word_bit64(d->gen[r], d->cols[p]))
                d->g[r][p >> 6] |= 1ull << (p & 63u);
    }
    for (unsigned id = 0; id < FTX_LDPC_K; ++id) {
        unsigned icol = id;
        while (icol < FTX_LDPC_N && !word_bit64(d->g[id], icol)) ++icol;
        if (icol >= FTX_LDPC_N)
            return 0;
        if (icol != id) {
            unsigned wa = id >> 6, wb = icol >> 6;
            uint64_t ba = 1ull << (id & 63u), bb = 1ull << (icol & 63u);
            for (unsigned r = 0; r < FTX_LDPC_K; ++r) {
                unsigned xa = (unsigned)((d->g[r][wa] >> (id & 63u)) & 1ull);
                unsigned xb = (unsigned)((d->g[r][wb] >> (icol & 63u)) & 1ull);
                if (xa != xb) {
                    if (wa == wb) d->g[r][wa] ^= ba | bb;
                    else { d->g[r][wa] ^= ba; d->g[r][wb] ^= bb; }
                }
            }
            uint16_t t = d->cols[id];
            d->cols[id] = d->cols[icol];
            d->cols[icol] = t;
        }
        for (unsigned r = 0; r < FTX_LDPC_K; ++r)
            if (r != id && word_bit64(d->g[r], id))
                words_xor64(d->g[r], d->g[id]);
    }
    uint64_t hd[WORDS64] = { 0ull, 0ull, 0ull };
    for (unsigned p = 0; p < FTX_LDPC_N; ++p) {
        unsigned orig = d->cols[p];
        float v = llr[orig];
        d->rel[p] = fabsf_fast(v);
        d->apmask_col[p] = apmask ? apmask[orig] : 0u;
        if (v > 0.0f) hd[p >> 6] |= 1ull << (p & 63u);
    }
    d->c0[0] = d->c0[1] = d->c0[2] = 0ull;
    for (unsigned r = 0; r < FTX_LDPC_K; ++r)
        if (word_bit64(hd, r))
            words_xor64(d->c0, d->g[r]);

    /* Mask covering the first OSD_NT=40 parity positions: [91..130], packed into one uint64_t. */
    uint64_t *p40 = d->p40;
    for (unsigned r = 0; r < FTX_LDPC_K; ++r)
        p40[r] = (d->g[r][1] >> 27) | ((d->g[r][2] & 7ull) << 37);

    uint64_t e0[WORDS64] = { d->c0[0] ^ hd[0], d->c0[1] ^ hd[1], d->c0[2] ^ hd[2] };
    float m0 = 0.0f;
    for (unsigned p = 0; p < FTX_LDPC_K; ++p)
        if (word_bit64(e0, p)) m0 += d->rel[p];
    float dmin = m0 + parity_distance64(e0, d->rel);
    uint64_t best[WORDS64] = { d->c0[0], d->c0[1], d->c0[2] };

    for (unsigned i1 = FTX_LDPC_K; i1-- > 0u;) {
        if (d->apmask_col[i1])
            continue;
        float mr1 = d->rel[i1] * (word_bit64(e0, i1) ? -1.0f : 1.0f);
        uint64_t e1_0 = d->c0[0] ^ d->g[i1][0];
        uint64_t e1_1 = d->c0[1] ^ d->g[i1][1];
        uint64_t e1_2 = d->c0[2] ^ d->g[i1][2];
        uint64_t e1d[WORDS64] = { e1_0 ^ hd[0], e1_1 ^ hd[1], e1_2 ^ hd[2] };
        if (m0 + mr1 < dmin) {
            float dd = m0 + mr1 + parity_distance64(e1d, d->rel);
            if (dd < dmin) {
                dmin = dd;
                best[0] = e1_0; best[1] = e1_1; best[2] = e1_2;
            }
        }
        if (osd_order < 2)
            continue;
        /* Pruned order-2 double flips (WSJT-X ndeep=2 npre1=1): 1 XOR + 1 popcountll. */
        uint64_t e1_p40 = (e1d[1] >> 27) | ((e1d[2] & 7ull) << 37);
        float base1 = m0 + mr1;
        for (unsigned i2 = i1; i2-- > 0u;) {
            if ((unsigned)__builtin_popcountll(e1_p40 ^ p40[i2]) + 2u > OSD_NTHETA)
                continue;
            if (d->apmask_col[i2])
                continue;
            float mr2 = d->rel[i2] * (word_bit64(e0, i2) ? -1.0f : 1.0f);
            float base_d = base1 + mr2;
            if (base_d >= dmin)
                continue;
            uint64_t e2d[WORDS64] = { 0ull, e1d[1] ^ d->g[i2][1], e1d[2] ^ d->g[i2][2] };
            float dd = base_d + parity_distance64(e2d, d->rel);
            if (dd < dmin) {
                dmin = dd;
                best[0] = e1_0 ^ d->g[i2][0];
                best[1] = e1_1 ^ d->g[i2][1];
                best[2] = e1_2 ^ d->g[i2][2];
            }
        }
    }
    for (unsigned p = 0; p < FTX_LDPC_N; ++p)
        cw_out[d->cols[p]] = (uint8_t)word_bit64(best, p);
    return 1;
}

static int validate_codeword(const uint8_t *cw, const float *llr_raw, const uint8_t *apmask)
{
    uint8_t a91[FTX_LDPC_K_BYTES];
    fxp_rt_memset(a91, 0, sizeof(a91));
    unsigned ones = 0;
    for (unsigned i = 0; i < FTX_LDPC_K; ++i)
        if (cw[i]) { a91[i / 8u] |= (uint8_t)(1u << (7u - i % 8u)); ++ones; }
    if (ones == 0u)
        return 0;
    /* WSJT-X ft8b.f90:427-428 valid (i3, n3) message types. */
    unsigned n3 = ((unsigned)cw[71] << 2) | ((unsigned)cw[72] << 1) | (unsigned)cw[73];
    unsigned i3 = ((unsigned)cw[74] << 2) | ((unsigned)cw[75] << 1) | (unsigned)cw[76];
    if (i3 > 5u || (i3 == 0u && (n3 > 6u || n3 == 2u)))
        return 0;
    uint16_t extracted = ftx_extract_crc(a91);
    a91[9] &= 0xF8u;
    a91[10] = 0u;
    if (extracted != ftx_compute_crc(a91, 82))
        return 0;
    /* WSJT-X ft8b.f90:422 hard-error ceiling: count errors on unmasked channel bits
     * (matching WSJT-X AP-masked LLR behavior so QSO AP3..6 decodes down to -24 dB
     * while maintaining zero false decodes on noise). */
    unsigned nhard = 0u, nmask = 0u;
    for (unsigned i = 0; i < FTX_LDPC_N; ++i) {
        if (apmask && apmask[i]) {
            ++nmask;
            continue;
        }
        if ((cw[i] ? llr_raw[i] : -llr_raw[i]) < 0.0f)
            ++nhard;
    }
    unsigned limit = (nmask >= 50u) ? 34u : (nmask > 0u ? 35u : MAX_HARD_ERRORS);
    return nhard <= limit;
}

static int decode_llr(struct ft8_deep *d, const float *llr, const float *llr_raw,
                      const uint8_t *apmask, int allow_slow_osd, uint8_t *cw)
{
    unsigned ncheck = FTX_LDPC_M, min_ncheck = FTX_LDPC_M;
    DEEP_STAT(5);
    DEEP_DBG_RESET();
#ifdef FT8_SIM_TEST
    for (unsigned i = 0; i < FTX_LDPC_N; ++i) d->cw[i] = llr[i] > 0.0f;
    DEEP_DBG_SYND = (int)parity_errors(d, d->cw);
#endif
    int ok = belief_propagation(d, llr, apmask, &ncheck, &min_ncheck) &&
             validate_codeword(d->cw, llr_raw, apmask);
#ifdef FT8_SIM_TEST
    DEEP_DBG_NCHECK = (int)ncheck;
#endif
    if (ok) {
        fxp_rt_memcpy(cw, d->cw, FTX_LDPC_N);
        return 1;
    }
    /* Skip hopeless noise peaks while preserving full Order-2 OSD for real weak signals & QSOs.
     * allow_slow_osd: 2=QSO/a7 (always order-2), 1=primary pass, 0=secondary pass. */
    int osd_order = 0;
    if (allow_slow_osd >= 2)
        osd_order = 2;
    else if (allow_slow_osd == 1)
        osd_order = (min_ncheck <= 30u) ? 2 : (min_ncheck <= 34u ? 1 : 0);
    else
        osd_order = (min_ncheck <= 26u) ? 2 : (min_ncheck <= 30u ? 1 : 0);
    if (osd_order == 0)
        return 0;
    DEEP_STAT(4);
    if (osd_decode(d, d->zsave[1], apmask, osd_order, cw) && validate_codeword(cw, llr_raw, apmask)) {
#ifdef FT8_SIM_TEST
        DEEP_DBG_NCHECK = 101;
#endif
        return 1;
    }
    return 0;
}

/* ---- fine acquisition & decoding ------------------------------------------- */

struct deep_acq {
    float f_actual;
    float delf;
    float frac;
    float df;
    float alt;
    int jf, ibest;
    float t_off;
    unsigned hits;
    uint8_t is_qso;
};

static int deep_acquire(struct ft8_deep *d, float freq, float xdt_s, struct deep_acq *a)
{
    fxp_rt_memset(a, 0, sizeof(*a));
    a->is_qso = (uint8_t)is_near_qso(d, freq);
    extract_channel(d, freq);
    int i0 = iround((xdt_s + 0.5f + (float)CH_PREROLL / (float)CH_RATE) * (float)CH_RATE);
    if (i0 < 0) i0 = 0;
    if (i0 > (int)CH_CAP - FT8_NN * SPS) i0 = (int)CH_CAP - FT8_NN * SPS;
    select_refs(d, 5, 0.0f);
    int best_t = i0;
    float best_v = -1.0f;
    for (int di = -6; di <= 6; di += 2) {
        float v = sync8d(d, i0 + di);
        if (v > best_v) { best_v = v; best_t = i0 + di; }
    }
    for (int di = -1; di <= 1; di += 2) {
        float v = sync8d(d, best_t + di);
        if (v > best_v) { best_v = v; best_t = best_t + di; }
    }
    DEEP_STAT(0);
    /* Frequency twist search (+/-2.5 Hz in 0.5 Hz steps; extend once if edge wins).
     * Note: No global chan_power gate (strong adjacent stations would mask weak DX). */
    float fv[11];
    int jf = 5;
    for (int pass = 0; pass < 2; ++pass) {
        int kmax = 0;
        for (int j = 0; j < 11; ++j) {
            select_refs(d, j, 0.0f);
            fv[j] = sync8d(d, best_t);
            if (fv[j] > fv[kmax]) kmax = j;
        }
        jf = kmax;
        if (kmax > 0 && kmax < 10)
            break;
        if (pass == 1)
            break;
        freq += kmax == 0 ? -2.5f : 2.5f;
        extract_channel(d, freq);
    }
    const float bin_df = (float)FS / (float)BLK;
    float f_base = (float)iround(freq / bin_df) * bin_df;
    float delf = 0.5f * (float)(jf - 5);
    float frac = (jf > 0 && jf < 10) ? 0.5f * parabolic(fv[jf - 1], fv[jf], fv[jf + 1]) : 0.0f;
    select_refs(d, jf, frac);
    float ss[5];
    for (int di = -2; di <= 2; ++di) ss[di + 2] = sync8d(d, best_t + di);
    int kt = 0;
    for (int j = 1; j < 5; ++j) if (ss[j] > ss[kt]) kt = j;
    int ibest = best_t + kt - 2;
    float t_off = (kt > 0 && kt < 4) ? parabolic(ss[kt - 1], ss[kt], ss[kt + 1]) : 0.0f;

    /* Costas-only demod first: bail out immediately when nsync < 7 (6 in active QSO window). */
    const unsigned hgate = (a->is_qso && d->has_dx_ap) ? (HITS_GATE - 1u) : HITS_GATE;
    demod_symbols(d, ibest, 1);
    unsigned hits = sync_hits(d->cs), hits_grid = hits;
    if (hits < hgate)
        return 0;

    DEEP_STAT(6);
    demod_symbols(d, ibest, 0);
    float df = costas_phase_df(d->cs);
    if (df > 1.5f) df = 1.5f;
    if (df < -1.5f) df = -1.5f;
    float alt = 0.0f;
    if (df > 0.05f || df < -0.05f) {
        select_refs(d, jf, frac + df);
        demod_symbols(d, ibest, 0);
        hits = sync_hits(d->cs);
        if (hits >= hits_grid) {
            alt = -df;
        } else {
            alt = df;
            df = 0.0f;
            hits = hits_grid;
            select_refs(d, jf, frac);
            demod_symbols(d, ibest, 0);
        }
        if (alt < 0.2f && alt > -0.2f) alt = 0.0f;
    }
    a->f_actual = f_base + delf + frac + df;
    a->delf = delf;
    a->frac = frac;
    a->df = df;
    a->alt = alt;
    a->jf = jf;
    a->ibest = ibest;
    a->t_off = t_off;
    a->hits = hits;
    return hits >= hgate;
}

static int run_ap_pass(struct ft8_deep *d, uint8_t ap_type, const float *llr_base,
                       int allow_slow_osd, uint8_t *cw)
{
    float apmag = 0.0f;
    for (unsigned i = 0; i < FTX_LDPC_N; ++i) {
        float v = fabsf_fast(llr_base[i]);
        if (v > apmag) apmag = v;
    }
    apmag *= 1.01f;
    fxp_rt_memcpy(d->llr_ap, llr_base, sizeof(d->llr_ap));
    fxp_rt_memset(d->apmask, 0, sizeof(d->apmask));

    if (ap_type == 1u) {
        for (unsigned i = 0; i < 29u; ++i) {
            d->apmask[i] = 1u;
            d->llr_ap[i] = k_ap_cq[i] ? apmag : -apmag;
        }
        d->apmask[74] = d->apmask[75] = d->apmask[76] = 1u;
        d->llr_ap[74] = -apmag; d->llr_ap[75] = -apmag; d->llr_ap[76] = apmag;
    } else if (ap_type == 2u) {
        if (!d->has_my_ap) return 0;
        for (unsigned i = 0; i < 29u; ++i) {
            d->apmask[i] = 1u;
            d->llr_ap[i] = d->ap_my_bits[i] ? apmag : -apmag;
        }
        d->apmask[74] = d->apmask[75] = d->apmask[76] = 1u;
        d->llr_ap[74] = -apmag; d->llr_ap[75] = -apmag; d->llr_ap[76] = apmag;
    } else if (ap_type == 3u) {
        if (!d->has_my_ap || !d->has_dx_ap) return 0;
        for (unsigned i = 0; i < 29u; ++i) {
            d->apmask[i] = 1u;
            d->llr_ap[i] = d->ap_my_bits[i] ? apmag : -apmag;
            d->apmask[29u + i] = 1u;
            d->llr_ap[29u + i] = d->ap_dx_bits[i] ? apmag : -apmag;
        }
        d->apmask[74] = d->apmask[75] = d->apmask[76] = 1u;
        d->llr_ap[74] = -apmag; d->llr_ap[75] = -apmag; d->llr_ap[76] = apmag;
    } else if (ap_type >= 4u && ap_type <= 6u) {
        if (!d->has_my_ap || !d->has_dx_ap) return 0;
        const uint8_t *tail = (ap_type == 4u) ? k_ap_rrr : (ap_type == 5u ? k_ap_73 : k_ap_rr73);
        for (unsigned i = 0; i < 29u; ++i) {
            d->apmask[i] = 1u;
            d->llr_ap[i] = d->ap_my_bits[i] ? apmag : -apmag;
            d->apmask[29u + i] = 1u;
            d->llr_ap[29u + i] = d->ap_dx_bits[i] ? apmag : -apmag;
        }
        for (unsigned i = 0; i < 19u; ++i) {
            d->apmask[58u + i] = 1u;
            d->llr_ap[58u + i] = tail[i] ? apmag : -apmag;
        }
    } else {
        return 0;
    }
    return decode_llr(d, d->llr_ap, llr_base, d->apmask, allow_slow_osd, cw);
}

static int deep_try(struct ft8_deep *d, const struct deep_acq *a, float shift, int dt,
                    int run_ap, int redemod, uint8_t *cw, uint8_t *ap_used)
{
    if (redemod) {
        select_refs(d, a->jf, a->frac + a->df + shift);
        demod_symbols(d, a->ibest + dt, 0);
    }
    DEEP_STAT(1);
    *ap_used = 0u;
    const int qso_active = (a->is_qso && d->has_dx_ap);
    const int pri_mode = qso_active ? 2 : 1;
    const int sec_mode = qso_active ? 2 : 0;

    /* Pass 1: a (nsym=1) */
    DEEP_STAT(2);
    build_llr(d, d->llr, 1u);
    if (decode_llr(d, d->llr, d->llr, NULL, pri_mode, cw))
        return 1;

    /* Pass 2: d (per-bit normalized bm/den for fading channels) */
    DEEP_STAT(3);
    build_llr_norm(d, d->llr_ap);
    if (decode_llr(d, d->llr_ap, d->llr_ap, NULL, sec_mode, cw))
        return 1;

    /* Pass 3 & 4: coherent b (nsym=2) and c (nsym=3) for QSO window or promising sync */
    if (a->is_qso || a->hits >= HITS_COHERENT) {
        build_llr(d, d->llr_ap, 2u);
        if (decode_llr(d, d->llr_ap, d->llr_ap, NULL, sec_mode, cw))
            return 1;
        build_llr(d, d->llr_ap, 3u);
        if (decode_llr(d, d->llr_ap, d->llr_ap, NULL, sec_mode, cw))
            return 1;
    }

    /* AP passes on llra (WSJT-X ft8b.f90:274-400) */
    if (run_ap) {
        if (run_ap_pass(d, 1u, d->llr, sec_mode, cw)) { *ap_used = 1u; return 1; }
        if (d->has_my_ap && run_ap_pass(d, 2u, d->llr, pri_mode, cw)) { *ap_used = 2u; return 1; }
        if (a->is_qso && d->has_dx_ap) {
            if (run_ap_pass(d, 3u, d->llr, 2, cw)) { *ap_used = 3u; return 1; }
            if (run_ap_pass(d, 6u, d->llr, 2, cw)) { *ap_used = 6u; return 1; }
            if (run_ap_pass(d, 5u, d->llr, 2, cw)) { *ap_used = 5u; return 1; }
            if (run_ap_pass(d, 4u, d->llr, 2, cw)) { *ap_used = 4u; return 1; }
        }
    }
    return 0;
}

static int finalize_result(const struct ft8_deep *d, const uint8_t *cw, const struct deep_acq *a,
                           float f1, int dt, uint8_t ap_used, struct ft8_deep_result *out)
{
    uint8_t a91[FTX_LDPC_K_BYTES];
    fxp_rt_memset(a91, 0, sizeof(a91));
    for (unsigned i = 0; i < FTX_LDPC_K; ++i)
        if (cw[i]) a91[i / 8u] |= (uint8_t)(1u << (7u - i % 8u));

    /* Full 79-symbol SNR estimate (WSJT-X ft8b.f90:438-455). */
    uint8_t tones[FT8_TX_SYMBOLS];
    ft8_encode(a91, tones);
    float xsig = 0.0f, xnoi = 0.0f;
    for (unsigned i = 0; i < FT8_NN; ++i) {
        unsigned t = tones[i] & 7u;
        unsigned ios = (t + 4u) % 7u;
        const float *s = d->cs[i];
        xsig += s[2u * t] * s[2u * t] + s[2u * t + 1u] * s[2u * t + 1u];
        xnoi += s[2u * ios] * s[2u * ios] + s[2u * ios + 1u] * s[2u * ios + 1u];
    }
    float arg = xsig / fmaxf(xnoi, 1.0e-30f) - 1.0f;
    float snr = (arg > 0.1f) ? (10.0f * K->dsp.fast_log10f(arg) - 27.0f) : -28.0f;
    /* WSJT-X ft8b.f90:456 false-decode guard (allow down to -26 dB for locked QSO AP3..6/a7). */
    float snr_floor = (ap_used >= 3u) ? -26.0f : -24.0f;
    if (a->hits <= 10u && snr < snr_floor)
        return 0;
    if (snr < -24.0f) snr = -24.0f;
    if (snr > 40.0f) snr = 40.0f;

    fxp_rt_memset(out, 0, sizeof(*out));
    fxp_rt_memcpy(out->message.payload, a91, sizeof(out->message.payload));
    out->message.hash = ftx_extract_crc(a91);
    out->frequency_hz = f1;
    out->start_sample = (int32_t)(((float)(a->ibest + dt + (dt ? 0.0f : a->t_off)) - (float)CH_PREROLL) *
                                   ((float)FS / (float)CH_RATE));
    out->hits = (uint8_t)a->hits;
    out->snr_db = (int8_t)iround(snr);
    out->ap_type = ap_used;
    return 1;
}

int ft8_deep_decode(struct ft8_deep *d, float freq, float xdt_s, struct ft8_deep_result *out)
{
    if (!d || !out)
        return 0;
    struct deep_acq a;
    if (!deep_acquire(d, freq, xdt_s, &a))
        return 0;
    uint8_t cw[FTX_LDPC_N];
    uint8_t ap_used = 0u;
    float f1 = a.f_actual;
    int dt = 0;
    /* deep_acquire already demodulated at (frac + df, ibest): skip redundant demod! */
    int want_ap = (a.is_qso || a.hits >= HITS_AP);
    if (!deep_try(d, &a, 0.0f, 0, want_ap, 0, cw, &ap_used)) {
        if (!a.is_qso && a.hits < HITS_RETRY)
            return 0;
        if (a.alt != 0.0f && deep_try(d, &a, a.alt, 0, a.is_qso, 1, cw, &ap_used))
            f1 += a.alt;
        else if (deep_try(d, &a, 0.0f, 1, a.is_qso, 1, cw, &ap_used))
            dt = 1;
        else if (deep_try(d, &a, 0.0f, -1, a.is_qso, 1, cw, &ap_used))
            dt = -1;
        else
            return 0;
    }
    return finalize_result(d, cw, &a, f1, dt, ap_used, out);
}

/* ---- cross-slot a7 AP memory (previous same-parity slot, 30 s ago) ---------- */

void ft8_deep_a7_record(struct ft8_deep *d, uint8_t parity, float freq_hz, int32_t start_sample,
                        const char *decoded_text)
{
    if (!d || !decoded_text || !decoded_text[0])
        return;
    uint8_t p = parity & 1u;
    /* Mark any prev entry within +/-3 Hz as already decoded this slot. */
    for (unsigned i = 0; i < d->a7_prev_cnt[p]; ++i) {
        if (fabsf_fast(d->a7_prev[p][i].freq_hz - freq_hz) <= 3.5f)
            d->a7_prev[p][i].matched = 1u;
    }
    if (d->a7_curr_cnt[p] >= A7_CAP)
        return;
    /* Parse first 3 whitespace tokens: call1 call2 [grid4] */
    char tok[3][14];
    fxp_rt_memset(tok, 0, sizeof(tok));
    const char *s = decoded_text;
    for (int t = 0; t < 3; ++t) {
        while (*s == ' ') ++s;
        int j = 0;
        while (*s && *s != ' ' && j < 13) tok[t][j++] = *s++;
        tok[t][j] = '\0';
    }
    if (!tok[0][0] || !tok[1][0])
        return;
    /* Skip nonstandard/hashed calls. */
    for (int t = 0; t < 2; ++t)
        for (int j = 0; tok[t][j]; ++j)
            if (tok[t][j] == '<' || tok[t][j] == '/')
                return;
    struct a7_entry *e = &d->a7_curr[p][d->a7_curr_cnt[p]++];
    fxp_rt_memset(e, 0, sizeof(*e));
    e->freq_hz = freq_hz;
    e->start_sample = start_sample;
    fxp_rt_strlcpy(e->call1, tok[0], sizeof(e->call1));
    fxp_rt_strlcpy(e->call2, tok[1], sizeof(e->call2));
    if (fxp_rt_strlen(tok[2]) == 4u && tok[2][0] >= 'A' && tok[2][0] <= 'R' &&
        tok[2][1] >= 'A' && tok[2][1] <= 'R' && tok[2][2] >= '0' && tok[2][2] <= '9' &&
        tok[2][3] >= '0' && tok[2][3] <= '9')
        fxp_rt_strlcpy(e->grid4, tok[2], sizeof(e->grid4));
    e->active = 1u;
}

int ft8_deep_a7_count(const struct ft8_deep *d, uint8_t parity)
{
    return d ? (int)d->a7_prev_cnt[parity & 1u] : 0;
}

int ft8_deep_a7_try(struct ft8_deep *d, uint8_t parity, int idx, struct ft8_deep_result *out)
{
    if (!d || !out)
        return 0;
    uint8_t p = parity & 1u;
    if (idx < 0 || idx >= (int)d->a7_prev_cnt[p])
        return 0;
    const struct a7_entry *e = &d->a7_prev[p][idx];
    if (!e->active || e->matched)
        return 0;

    float xdt_s = (float)e->start_sample / (float)FS - 0.5f;
    struct deep_acq a;
    if (!deep_acquire(d, e->freq_hz, xdt_s, &a))
        return 0;
    build_llr(d, d->llr, 1u);

    uint8_t c1_bits[29], c2_bits[29];
    int is_cq = (fxp_rt_strcmp(e->call1, "CQ") == 0);
    int have_bits = is_cq ? encode_call_29bits("K1JT", e->call2, NULL, c2_bits)
                          : encode_call_29bits(e->call1, e->call2, c1_bits, c2_bits);
    if (!have_bits)
        return 0;

    float apmag = 0.0f;
    for (unsigned i = 0; i < FTX_LDPC_N; ++i) {
        float v = fabsf_fast(d->llr[i]);
        if (v > apmag) apmag = v;
    }
    apmag *= 1.01f;
    fxp_rt_memcpy(d->llr_ap, d->llr, sizeof(d->llr_ap));
    fxp_rt_memset(d->apmask, 0, sizeof(d->apmask));
    for (unsigned i = 0; i < 29u; ++i) {
        d->apmask[i] = 1u;
        d->llr_ap[i] = (is_cq ? k_ap_cq[i] : c1_bits[i]) ? apmag : -apmag;
        d->apmask[29u + i] = 1u;
        d->llr_ap[29u + i] = c2_bits[i] ? apmag : -apmag;
    }
    d->apmask[74] = d->apmask[75] = d->apmask[76] = 1u;
    d->llr_ap[74] = -apmag; d->llr_ap[75] = -apmag; d->llr_ap[76] = apmag;

    uint8_t cw[FTX_LDPC_N];
    if (!decode_llr(d, d->llr_ap, d->llr, d->apmask, 2, cw))
        return 0;
    return finalize_result(d, cw, &a, a.f_actual, 0, 7u, out);
}

/* ---- fast decimated complex-gain GFSK subtraction (~100x faster) ----------- */

static inline float ref_inst_freq(const struct ft8_deep *d, const uint8_t *tones, int n)
{
    if (n < 0 || n >= (int)FRAME)
        return BAUD * (float)tones[0];
    int s = n / (int)TX_SPS;
    int rem = n - s * (int)TX_SPS;
    /* Middle half of every symbol has settled bt=2 GFSK pulse -> fast path! */
    if (rem >= (int)(TX_SPS / 4) && rem < (int)(3 * TX_SPS / 4))
        return BAUD * (float)tones[s];
    float f_inst = 0.0f;
    for (int j = s - 1; j <= s + 1; ++j) {
        int u = n - j * (int)TX_SPS + (int)TX_SPS;
        if (u < 0 || u >= (int)PULSE_CAP)
            continue;
        int ti = j < 0 ? 0 : (j > (int)FT8_TX_SYMBOLS - 1 ? (int)FT8_TX_SYMBOLS - 1 : j);
        f_inst += BAUD * (float)tones[ti] * d->pulse[u];
    }
    return f_inst;
}

static float smooth_decimated_gain(struct ft8_deep *d, const struct deep_sub_scratch *ss,
                                   int slot, int store_gain)
{
    const float *br = ss->blk_re[slot];
    const float *bi = ss->blk_im[slot];
    const float *bd = ss->blk_den[slot];
    const float *win = d->sub_win;
    float score = 0.0f;
    for (unsigned m = 0; m < SUB_NBLK; ++m) {
        float gr = 0.0f, gi = 0.0f, den = 0.0f;
        int lo = (int)m - (int)SUB_H_BLK;
        int hi = (int)m + (int)SUB_H_BLK;
        if (lo < 0) lo = 0;
        if (hi >= (int)SUB_NBLK) hi = (int)SUB_NBLK - 1;
        for (int j = lo; j <= hi; ++j) {
            float w = win[j - (int)m + (int)SUB_H_BLK];
            gr += br[j] * w;
            gi += bi[j] * w;
            den += bd[j] * w;
        }
        if (den > 1.0e-4f) {
            gr /= den;
            gi /= den;
        } else {
            gr = gi = 0.0f;
        }
        if (store_gain) {
            d->gain[2u * m] = gr;
            d->gain[2u * m + 1u] = gi;
        }
        score += gr * gr + gi * gi;
    }
    if (store_gain) {
        d->gain[2u * SUB_NBLK] = d->gain[2u * (SUB_NBLK - 1u)];
        d->gain[2u * SUB_NBLK + 1u] = d->gain[2u * (SUB_NBLK - 1u) + 1u];
    }
    return score;
}

void ft8_deep_subtract(struct ft8_deep *d, int16_t *pcm, uint32_t length, const uint8_t *tones,
                       float f0, float t_start)
{
    if (!d || !pcm || !tones || length < FRAME)
        return;
    struct deep_sub_scratch *ss = (struct deep_sub_scratch *)d->fft_buf;
    int n0 = iround(t_start * (float)FS);
    const int offs[3] = { n0 - SUB_STEP, n0, n0 + SUB_STEP };

    /* Pass 1: single GFSK reference synthesis evaluates all 3 timing offsets simultaneously. */
    fxp_rt_memset(ss->blk_re, 0, sizeof(ss->blk_re));
    fxp_rt_memset(ss->blk_im, 0, sizeof(ss->blk_im));
    fxp_rt_memset(ss->blk_den, 0, sizeof(ss->blk_den));

    float phase = 0.0f;
    const float k_phase = TWO_PI / (float)FS;
    for (unsigned k = 0; k < TX_SPS + FRAME; ++k) {
        int n = (int)k - (int)TX_SPS;
        phase += (f0 + ref_inst_freq(d, tones, n)) * k_phase;
        if (phase >= TWO_PI) phase -= TWO_PI;
        if (n < 0)
            continue;
        float cr = lut_cos(d, phase);
        float ci = lut_sin(d, phase);
        float ramp = 1.0f;
        if (n < (int)NRAMP)
            ramp = 0.5f * (1.0f - lut_cos(d, 3.14159265358979f * (float)n / (float)NRAMP));
        else if (n >= (int)FRAME - (int)NRAMP)
            ramp = 0.5f * (1.0f + lut_cos(d, 3.14159265358979f * (float)(n - ((int)FRAME - (int)NRAMP)) / (float)NRAMP));
        float cr_r = cr * ramp, ci_r = -ci * ramp, r2 = ramp * ramp;
        unsigned m = (unsigned)n / SUB_DEC;
        for (int s = 0; s < 3; ++s) {
            int pos = offs[s] + n;
            if (pos >= 0 && (uint32_t)pos < length) {
                float xr = (float)pcm[pos];
                ss->blk_re[s][m] += xr * cr_r;
                ss->blk_im[s][m] += xr * ci_r;
                ss->blk_den[s][m] += r2;
            }
        }
    }
    float sc[3];
    for (int s = 0; s < 3; ++s)
        sc[s] = smooth_decimated_gain(d, ss, s, 0);
    float off = parabolic(sc[0], sc[1], sc[2]);
    if (off > 1.0f) off = 1.0f;
    if (off < -1.0f) off = -1.0f;
    int nstart = n0 + iround(off * (float)SUB_STEP);

    /* If refined offset matches one of the 3 cached slots, reuse directly; else recompute once. */
    int hit_slot = -1;
    for (int s = 0; s < 3; ++s)
        if (nstart == offs[s]) hit_slot = s;
    if (hit_slot >= 0) {
        smooth_decimated_gain(d, ss, hit_slot, 1);
    } else {
        fxp_rt_memset(ss->blk_re[0], 0, sizeof(ss->blk_re[0]));
        fxp_rt_memset(ss->blk_im[0], 0, sizeof(ss->blk_im[0]));
        fxp_rt_memset(ss->blk_den[0], 0, sizeof(ss->blk_den[0]));
        phase = 0.0f;
        for (unsigned k = 0; k < TX_SPS + FRAME; ++k) {
            int n = (int)k - (int)TX_SPS;
            phase += (f0 + ref_inst_freq(d, tones, n)) * k_phase;
            if (phase >= TWO_PI) phase -= TWO_PI;
            if (n < 0)
                continue;
            int pos = nstart + n;
            if (pos < 0 || (uint32_t)pos >= length)
                continue;
            float cr = lut_cos(d, phase), ci = lut_sin(d, phase);
            float ramp = 1.0f;
            if (n < (int)NRAMP)
                ramp = 0.5f * (1.0f - lut_cos(d, 3.14159265358979f * (float)n / (float)NRAMP));
            else if (n >= (int)FRAME - (int)NRAMP)
                ramp = 0.5f * (1.0f + lut_cos(d, 3.14159265358979f * (float)(n - ((int)FRAME - (int)NRAMP)) / (float)NRAMP));
            unsigned m = (unsigned)n / SUB_DEC;
            float xr = (float)pcm[pos];
            ss->blk_re[0][m] += xr * cr * ramp;
            ss->blk_im[0][m] -= xr * ci * ramp;
            ss->blk_den[0][m] += ramp * ramp;
        }
        smooth_decimated_gain(d, ss, 0, 1);
    }

    /* Subtract 2*Re(gain(t) * ref(t)) in place. Channelizer is refreshed once per pass. */
    phase = 0.0f;
    for (unsigned k = 0; k < TX_SPS + FRAME; ++k) {
        int n = (int)k - (int)TX_SPS;
        phase += (f0 + ref_inst_freq(d, tones, n)) * k_phase;
        if (phase >= TWO_PI) phase -= TWO_PI;
        if (n < 0)
            continue;
        int pos = nstart + n;
        if (pos < 0 || (uint32_t)pos >= length)
            continue;
        float cr = lut_cos(d, phase), ci = lut_sin(d, phase);
        float ramp = 1.0f;
        if (n < (int)NRAMP)
            ramp = 0.5f * (1.0f - lut_cos(d, 3.14159265358979f * (float)n / (float)NRAMP));
        else if (n >= (int)FRAME - (int)NRAMP)
            ramp = 0.5f * (1.0f + lut_cos(d, 3.14159265358979f * (float)(n - ((int)FRAME - (int)NRAMP)) / (float)NRAMP));
        cr *= ramp;
        ci *= ramp;
        int nc = n - (int)(SUB_DEC / 2);
        float gr, gi;
        if (nc <= 0) {
            gr = d->gain[0];
            gi = d->gain[1];
        } else {
            unsigned m = (unsigned)nc / SUB_DEC;
            if (m >= SUB_NBLK - 1u) {
                gr = d->gain[2u * (SUB_NBLK - 1u)];
                gi = d->gain[2u * (SUB_NBLK - 1u) + 1u];
            } else {
                float frac = (float)(nc - (int)(m * SUB_DEC)) * (1.0f / (float)SUB_DEC);
                float g0r = d->gain[2u * m], g0i = d->gain[2u * m + 1u];
                float g1r = d->gain[2u * (m + 1u)], g1i = d->gain[2u * (m + 1u) + 1u];
                gr = g0r + (g1r - g0r) * frac;
                gi = g0i + (g1i - g0i) * frac;
            }
        }
        int32_t v = (int32_t)pcm[pos] - iround(2.0f * (gr * cr - gi * ci));
        pcm[pos] = (int16_t)(v < -32768 ? -32768 : (v > 32767 ? 32767 : v));
    }
}

#ifdef FT8_SIM_TEST
int ft8_sim_deep_dump_impl(struct ft8_deep *d, float f0, float *dst, int cap)
{
    extract_channel(d, f0);
    int n = CH_CAP < (unsigned)cap ? (int)CH_CAP : cap;
    fxp_rt_memcpy(dst, d->channel, (size_t)n * 2u * sizeof(float));
    return n;
}

void ft8_sim_deep_spec_impl(struct ft8_deep *d, int blk, int first_bin, int count, float *dst)
{
    const int16_t *sp = d->spec + (size_t)blk * SPEC_BINS * 2u;
    float sc = d->inv_scale[blk];
    for (int i = 0; i < count; ++i) {
        int bin = first_bin + i - SPEC_LO_BIN;
        dst[2u * i] = bin >= 0 && bin < (int)SPEC_BINS ? (float)sp[2u * bin] * sc : 0.0f;
        dst[2u * i + 1u] = bin >= 0 && bin < (int)SPEC_BINS ? (float)sp[2u * bin + 1u] * sc : 0.0f;
    }
}

void ft8_sim_deep_fftcheck_impl(struct ft8_deep *d, float *out)
{
    float *zr = d->fft_buf, *zi = d->fft_buf + BLK_CPLX;
    static float r0[BLK_CPLX], r1[BLK_CPLX];
    uint32_t seed = 12345u;
    for (unsigned i = 0; i < BLK_CPLX; ++i) {
        seed = seed * 1664525u + 1013904223u;
        r0[i] = (float)(int32_t)(seed >> 8) / 16777216.0f;
        seed = seed * 1664525u + 1013904223u;
        r1[i] = (float)(int32_t)(seed >> 8) / 16777216.0f;
    }
    for (unsigned i = 0; i < BLK_CPLX; ++i) { zr[i] = r0[i]; zi[i] = r1[i]; }
    fft_cpx(zr, zi, BLK_CPLX, d->tw_c, d->tw_s, 0);
    const unsigned bins[4] = { 0u, 1u, 777u, 4095u };
    for (unsigned q = 0; q < 4u; ++q) {
        unsigned k = bins[q];
        float sr = 0.0f, si = 0.0f;
        for (unsigned i = 0; i < BLK_CPLX; ++i) {
            float c, s;
            sincos_precise(TWO_PI * (float)((k * i) % BLK_CPLX) / (float)BLK_CPLX, &c, &s);
            sr += r0[i] * c + r1[i] * s;
            si += r1[i] * c - r0[i] * s;
        }
        out[2u * q] = deep_sqrtf(zr[k] * zr[k] + zi[k] * zi[k]);
        out[2u * q + 1u] = deep_sqrtf(sr * sr + si * si);
    }
}

int ft8_sim_deep_probe3_impl(struct ft8_deep *d, float f0, float xdt, float base, float step, int n, float *out, int *info)
{
    struct deep_acq a;
    int ok = deep_acquire(d, f0, xdt, &a);
    info[0] = ok;
    info[1] = (int)a.hits;
    info[2] = 0;
    info[3] = a.jf;
    info[4] = iround(a.frac * 1000.0f);
    info[5] = iround(a.df * 1000.0f);
    info[6] = iround(a.alt * 1000.0f);
    info[7] = a.ibest;
    if (!ok)
        return 0;
    for (int k = 0; k < n; ++k) {
        float *o = out + (3 * FTX_LDPC_N + 6) * (size_t)k;
        select_refs(d, a.jf, a.frac + a.df + base + step * (float)k);
        demod_symbols(d, a.ibest, 0);
        for (unsigned nsym = 1; nsym <= 3; ++nsym) {
            build_llr(d, d->llr, nsym);
            fxp_rt_memcpy(o + (nsym - 1u) * FTX_LDPC_N, d->llr, FTX_LDPC_N * sizeof(float));
            for (unsigned i = 0; i < FTX_LDPC_N; ++i) d->cw[i] = d->llr[i] > 0.0f;
            o[3 * FTX_LDPC_N + (nsym - 1u) * 2u] = (float)parity_errors(d, d->cw);
            uint8_t cw[FTX_LDPC_N];
            o[3 * FTX_LDPC_N + (nsym - 1u) * 2u + 1u] = (float)decode_llr(d, d->llr, d->llr, NULL, 1, cw);
        }
    }
    return 1;
}
#endif
