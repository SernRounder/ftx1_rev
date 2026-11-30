/* Standalone C11 CW Skimmer 2.1 decoder engine for FTX-1F DISPLAY.
   Real-audio only (16 kHz -> 12 kHz, 1024-pt rfft, <= 8 channels), zero heap,
   zero libm, zero UI/VFP cross-contamination. */

#include "cw_skimmer.h"
#include <stddef.h>

#define CW_PI 3.14159265358979323846f
#define CW_TWO_PI 6.28318530717958647692f
#define CW_HALF_PI 1.57079632679489661923f
#define CW_LN2_HI 0.693359375f
#define CW_LN2_LO (-2.1219444005469058e-4f)
#define CW_INV_LN2 1.44269504088896340736f
#define CW_SQRT2 1.41421356237309504880f
#define CW_LN3 1.0986122886681098f
#define CW_LN8 2.0794415416798357f
#define CW_LN300 5.703782474656201f
#define CW_LN1_5 0.4054651081081644f
#define CW_BIN_HZ ((float)CW_SKIMMER_FS / (float)CW_SKIMMER_FFT_N)
#define CW_NEG_INF (-10000.0f)

static void cw_zero(void *dst, size_t n)
{
    const uintptr_t addr = (uintptr_t)dst;
    if (((addr | n) & 3u) == 0u) {
        uint32_t *p32 = dst;
        const size_t words = n / 4u;
        for (size_t i = 0; i < words; ++i)
            p32[i] = 0u;
        return;
    }
    uint8_t *p = dst;
    for (size_t i = 0; i < n; ++i)
        p[i] = 0;
}

static inline float cw_fabsf(float x)
{
    union { float f; uint32_t u; } v = { x };
    v.u &= 0x7fffffffu;
    return v.f;
}

static inline int cw_roundf_i(float x)
{
    return (int)(x >= 0.0f ? (x + 0.5f) : (x - 0.5f));
}

static inline float cw_sqrtf(float x)
{
    if (x <= 0.0f)
        return 0.0f;
#if defined(__ARM_FP)
    float r;
    __asm__("vsqrt.f32 %0, %1" : "=t"(r) : "t"(x));
    return r;
#else
    return __builtin_sqrtf(x);
#endif
}

static float cw_expf(float x)
{
    if (x <= -87.0f)
        return 0.0f;
    if (x >= 88.0f)
        return 1e38f;
    const float kf = x * CW_INV_LN2;
    const int k = cw_roundf_i(kf);
    const float fk = (float)k;
    const float r = (x - fk * CW_LN2_HI) - fk * CW_LN2_LO;
    float p = 1.0f + r * (1.0f + r * (0.5f + r * (0.16666667f +
              r * (0.041666668f + r * 0.0083333338f))));
    union { uint32_t u; float f; } scale;
    scale.u = (uint32_t)(k + 127) << 23;
    return p * scale.f;
}

static float cw_logf(float x)
{
    if (x <= 0.0f)
        return -87.3f;
    union { float f; uint32_t u; } v = { x };
    int e = (int)((v.u >> 23) & 0xffu) - 127;
    v.u = (v.u & 0x007fffffu) | 0x3f800000u;
    float m = v.f;
    if (m >= CW_SQRT2) {
        m *= 0.5f;
        ++e;
    }
    const float f = (m - 1.0f) / (m + 1.0f);
    const float f2 = f * f;
    const float poly = 1.0f + f2 * (0.33333334f + f2 * (0.2f +
                       f2 * (0.14285715f + f2 * 0.11111111f)));
    return 2.0f * f * poly + (float)e * 0.6931471805599453f;
}

static inline float cw_safe_ln(float x)
{
    return cw_logf(x < 1e-12f ? 1e-12f : x);
}

static float cw_tanhf(float x)
{
    const float ax = cw_fabsf(x);
    if (ax >= 9.5f)
        return x >= 0.0f ? 1.0f : -1.0f;
    if (ax < 1e-4f)
        return x;
    const float e = cw_expf(-2.0f * ax);
    const float t = (1.0f - e) / (1.0f + e);
    return x >= 0.0f ? t : -t;
}

static inline float cw_sigmoid(float x)
{
    return 0.5f * cw_tanhf(x) + 0.5f;
}

static float cw_sin_core(float x)
{
    /* Reduce to [-pi, pi], then [-pi/2, pi/2] */
    const int k = cw_roundf_i(x * (1.0f / CW_TWO_PI));
    float y = x - (float)k * CW_TWO_PI;
    if (y > CW_HALF_PI)
        y = CW_PI - y;
    else if (y < -CW_HALF_PI)
        y = -CW_PI - y;
    const float y2 = y * y;
    return y * (1.0f + y2 * (-0.16666667f + y2 * (0.0083333338f +
           y2 * (-0.0001984127f + y2 * 2.7557319e-6f))));
}

static inline float cw_sinf(float x) { return cw_sin_core(x); }
static inline float cw_cosf(float x) { return cw_sin_core(x + CW_HALF_PI); }

#ifdef CW_SKIMMER_HOST
float cw_test_expf(float x) { return cw_expf(x); }
float cw_test_logf(float x) { return cw_logf(x); }
float cw_test_tanhf(float x) { return cw_tanhf(x); }
float cw_test_sinf(float x) { return cw_sinf(x); }
float cw_test_cosf(float x) { return cw_cosf(x); }
#endif

/* Exact O(1)-amortized Van Herk / Gil-Werman sliding min/max filters. */
#define DEFINE_SLIDE(NAME, STRUCT, LEN, CMP) \
static void NAME##_reset(struct STRUCT *s) { \
    for (int i = 0; i < 2 * (LEN); ++i) s->buf[i] = 0.0f; \
    s->idx = -1; s->running = 0.0f; s->last = 0.0f; \
} \
static float NAME##_proc(struct STRUCT *s, float x) { \
    const int n = (LEN); \
    if (s->idx == -1) { \
        for (int i = 0; i < n; ++i) s->buf[i] = x; \
        s->idx = n - 1; s->running = x; s->last = x; \
        return x; \
    } \
    ++s->idx; \
    s->buf[s->idx] = x; \
    float out; \
    if (s->idx < 2 * n - 1) { \
        if (x CMP s->running) s->running = x; \
        const float prev = s->buf[s->idx - n]; \
        out = (s->running CMP prev) ? s->running : prev; \
    } else { \
        float run = s->buf[s->idx]; \
        for (int d = n - 2; d >= 0; --d) { \
            s->buf[d] = run; \
            const float v = s->buf[n + d]; \
            if (v CMP run) run = v; \
        } \
        out = run; \
        s->running = x; \
        s->idx -= n; \
    } \
    s->last = out; \
    return out; \
}

DEFINE_SLIDE(slide11_max, cw_slide11, 11, >)
DEFINE_SLIDE(slide51_min, cw_slide51, 51, <)
DEFINE_SLIDE(slide17_max, cw_slide17, 17, >)
DEFINE_SLIDE(slide111_min, cw_slide111, 111, <)

static void avg71_reset(struct cw_avg71 *a)
{
    for (int i = 0; i < 71; ++i) a->buf[i] = 0.0f;
    a->sum = 0.0f;
    a->pos = 0;
}

static float avg71_proc(struct cw_avg71 *a, float x)
{
    a->sum += x - a->buf[a->pos];
    a->buf[a->pos] = x;
    a->pos = (a->pos + 1 == 71) ? 0 : a->pos + 1;
    return a->sum * (1.0f / 71.0f);
}

static void avg9_reset(struct cw_avg9 *a)
{
    for (int i = 0; i < 9; ++i) a->buf[i] = 0.0f;
    a->sum = 0.0f;
    a->pos = 0;
}

static float avg9_proc(struct cw_avg9 *a, float x)
{
    a->sum += x - a->buf[a->pos];
    a->buf[a->pos] = x;
    a->pos = (a->pos + 1 == 9) ? 0 : a->pos + 1;
    return a->sum * (1.0f / 9.0f);
}

/* Spectral shape matcher (0x53af64..0x53b198). */
static void matcher_reset(struct cw_matcher *m, int ibin)
{
    if (ibin >= 0)
        m->ibin = ibin;
    m->ffrac = 0.0f;
    m->fc = 0.0f;
    m->f10 = 0.0f;
    m->f14 = 0.0f;
    for (int i = 0; i < 21; ++i)
        m->snap[i] = 0.0f;
}

static void matcher_track_freq(struct cw_matcher *m, const float *peak_ratio)
{
    for (int d = -2; d <= 2; ++d) {
        const int k = m->ibin + d;
        if (k < CW_SKIMMER_LO_BIN || k > CW_SKIMMER_HI_BIN)
            continue;
        const float v = peak_ratio[k];
        if (v > 7.5f && v > peak_ratio[k - 1] && v > peak_ratio[k + 1]) {
            m->ffrac = 0.97f * m->ffrac + 0.03f * (float)d;
            const int step = cw_roundf_i(m->ffrac);
            const int nb = m->ibin + step;
            if (nb >= CW_SKIMMER_LO_BIN && nb <= CW_SKIMMER_HI_BIN)
                m->ibin = nb;
            m->ffrac -= (float)step;
            break;
        }
    }
}

static void matcher_process(struct cw_matcher *m, const float *spec, float noise)
{
    int bin = m->ibin;
    if (bin < 10)
        bin = 10;
    if (bin > CW_SKIMMER_N_BINS - 11)
        bin = CW_SKIMMER_N_BINS - 11;
    if (noise < 1e-20f)
        noise = spec[bin];
    const float scale = 1.0f / (1e-12f + noise);
    const int lo = bin - 10;
    for (int i = 0; i < 21; ++i)
        m->snap[i] = spec[lo + i] * scale;
    float s = 0.0f;
    for (int i = 4; i <= 8; ++i)
        s += cw_logf(1e-12f + m->snap[10 - i] * m->snap[10 + i]);
    m->f14 = cw_expf(s * (1.0f / 16.0f));
    m->fc = cw_sqrtf(m->snap[10]);
    m->f10 = m->fc - m->f14;
}

/* 38-slot zero-phase aligned envelope & adaptive threshold tracker. */
static void envelope_reset(struct cw_envelope *e)
{
    avg71_reset(&e->avg71);
    slide17_max_reset(&e->max17);
    avg9_reset(&e->avg9);
    slide111_min_reset(&e->min111);
    for (int i = 0; i < CW_SKIMMER_ENV_SLOTS; ++i) {
        e->amp[i] = 0.0f;
        e->raw_contrast[i] = 0.0f;
        e->despiked[i] = 0.0f;
        e->mean71[i] = 0.0f;
        e->base_thr[i] = 0.0f;
        e->dip_min_thr[i] = 0.0f;
        e->final_thr[i] = 0.0f;
        e->active[i] = 0;
    }
}

static void envelope_process(struct cw_envelope *e, float amp, float contrast)
{
    for (int i = 0; i < CW_SKIMMER_ENV_SLOTS - 1; ++i) {
        e->amp[i] = e->amp[i + 1];
        e->raw_contrast[i] = e->raw_contrast[i + 1];
        e->despiked[i] = e->despiked[i + 1];
        e->mean71[i] = e->mean71[i + 1];
        e->base_thr[i] = e->base_thr[i + 1];
        e->dip_min_thr[i] = e->dip_min_thr[i + 1];
        e->final_thr[i] = e->final_thr[i + 1];
        e->active[i] = e->active[i + 1];
    }
    const float c_in = contrast < 0.0f ? 0.0f : contrast;
    e->amp[37] = amp;
    e->raw_contrast[37] = c_in;

    const float t1 = e->raw_contrast[35] < e->raw_contrast[36]
                   ? e->raw_contrast[35] : e->raw_contrast[36];
    const float t2 = e->raw_contrast[36] < e->raw_contrast[37]
                   ? e->raw_contrast[36] : e->raw_contrast[37];
    const float desp = t1 > t2 ? t1 : t2;
    e->despiked[36] = desp;

    const float m71 = avg71_proc(&e->avg71, desp);
    e->mean71[1] = m71;
    e->active[1] = (uint8_t)(e->active[0] ? (m71 > 0.4f) : (m71 > 0.5f));

    float sm = avg9_proc(&e->avg9, slide17_max_proc(&e->max17, desp));
    if (sm < 0.0f)
        sm = 0.0f;
    float excess = sm - 0.8f;
    if (excess < 0.0f)
        excess = 0.0f;
    e->base_thr[24] = 0.8f + 0.35f * excess;

    float nb_max = e->despiked[22];
    if (e->despiked[24] > nb_max)
        nb_max = e->despiked[24];

    float cand = 3.0f;
    if (e->despiked[23] >= nb_max && e->base_thr[23] <= 3.0f &&
        e->despiked[23] > 0.5f * (3.0f + e->final_thr[0])) {
        float c23 = e->raw_contrast[23];
        if (c23 < 0.0f)
            c23 = 0.0f;
        float ex23 = c23 - 0.8f;
        if (ex23 < 0.0f)
            ex23 = 0.0f;
        cand = 0.8f + 0.35f * ex23;
        if (cand > 3.0f)
            cand = 3.0f;
    }

    const float dm = slide111_min_proc(&e->min111, cand);
    e->dip_min_thr[1] = dm;
    e->final_thr[1] = e->base_thr[1] > dm ? e->base_thr[1] : dm;
}

/* 5D log-normal element timing estimator (168-partition BMA + correlated Kalman). */
static void stats_widen(struct cw_stats *st)
{
    for (int i = 0; i < 5; ++i) {
        st->var[i] = cw_init_var[i];
        for (int j = 0; j < 5; ++j)
            st->cov[i][j] = cw_init_cov[i][j];
    }
    st->updated = 1;
}

static void stats_reset(struct cw_stats *st)
{
    for (int i = 0; i < 5; ++i)
        st->mu[i] = cw_init_mu[i];
    stats_widen(st);
    st->batch_len = 0;
    st->pending_len = 0;
    st->updated = 0;
    st->first_batch = 1;
    st->just_calibrated = 0;
}

static float stats_wpm(const struct cw_stats *st)
{
    const float num = 112.5f * (0.58f + 3.0f * 0.42f + 0.65f);
    const float den = 0.58f * cw_expf(st->mu[0]) +
                      0.42f * cw_expf(st->mu[1]) +
                      0.65f * cw_expf(st->mu[2]);
    return den > 0.0f ? num / den : 0.0f;
}

static float stats_prob_elem_len(const struct cw_stats *st, int cls, float length)
{
    const float ln_len = cw_logf(length);
    const float diff = ln_len - st->mu[cls];
    const float r = st->var[cls];
    const float gauss = cw_expf(-(diff * diff) / (2.0f * r)) / cw_sqrtf(CW_TWO_PI * r);
    float p = gauss / length;

    if (cls == 3) {
        p *= (0.23f - 0.0001f);
        const float lo = 3.0f * cw_sqrtf(st->cov[2][2] > 0.0f ? st->cov[2][2] : 0.0f) + st->mu[2];
        const float hi = 3.0f * cw_sqrtf(st->cov[4][4] > 0.0f ? st->cov[4][4] : 0.0f) + st->mu[3];
        if (lo < hi && ln_len > lo && ln_len < hi)
            p += 0.0001f / (hi - lo);
    } else if (cls == 4) {
        p *= (0.12f - 0.1f);
        const float lo = 3.0f * cw_sqrtf(st->cov[3][3] > 0.0f ? st->cov[3][3] : 0.0f) + st->mu[3];
        const float hi = 300.0f;
        if (lo < hi && ln_len > lo && ln_len < hi)
            p += 0.1f / (hi - lo);
    } else {
        p *= cw_element_priors[cls];
    }
    return p;
}

static float stats_prob_len(const struct cw_stats *st, int signed_len)
{
    if (signed_len > 0) {
        const float fl = (float)signed_len;
        return stats_prob_elem_len(st, 0, fl) + stats_prob_elem_len(st, 1, fl);
    }
    const float fl = (float)(-signed_len);
    return stats_prob_elem_len(st, 2, fl) +
           stats_prob_elem_len(st, 3, fl) +
           stats_prob_elem_len(st, 4, fl);
}

static void stats_calc_class(const struct cw_stats *st, struct cw_elem *e)
{
    if (e->length > 0) {
        const float fl = (float)e->length;
        const float p0 = stats_prob_elem_len(st, 0, fl);
        const float p1 = stats_prob_elem_len(st, 1, fl);
        e->probs[0] = p0;
        e->probs[1] = p1;
        e->probs[2] = e->probs[3] = e->probs[4] = 0.0f;
        e->cls = (uint8_t)(p0 > p1 ? 0 : 1);
    } else {
        const float fl = (float)(-e->length);
        const float p2 = stats_prob_elem_len(st, 2, fl);
        const float p3 = stats_prob_elem_len(st, 3, fl);
        float p4 = stats_prob_elem_len(st, 4, fl);
        if (p4 < 0.0001f)
            p4 = 0.0001f;
        e->probs[0] = e->probs[1] = 0.0f;
        e->probs[2] = p2;
        e->probs[3] = p3;
        e->probs[4] = p4;
        const float best = p3 > p4 ? p3 : p4;
        if (p2 > best)
            e->cls = 2;
        else if (p3 >= p4)
            e->cls = 3;
        else
            e->cls = 4;
    }
}

static void stats_kalman_update(struct cw_stats *st, int cls, float log_len)
{
    const float y = log_len < CW_LN300 ? log_len : CW_LN300;
    const float d = st->mu[cls] - y;
    float r_new = st->first_batch
        ? (0.5f * st->var[cls] + 0.5f * d * d)
        : (0.8f * st->var[cls] + 0.2f * d * d);

    const float inv_mu = 1.0f / st->mu[cls];
    const float lo = (0.15f * inv_mu) * (0.15f * inv_mu);
    const float hi_k = (cls == 4 ? 1.0f : 0.5f) * inv_mu;
    const float hi = hi_k * hi_k;
    if (r_new < lo)
        r_new = lo;
    else if (r_new > hi)
        r_new = hi;
    st->var[cls] = r_new;

    float p_pred[5][5];
    for (int i = 0; i < 5; ++i)
        for (int j = 0; j < 5; ++j)
            p_pred[i][j] = st->cov[i][j] + 0.003f * cw_init_cov[i][j];

    const float inv_denom = 1.0f / (r_new + p_pred[cls][cls]);
    const float inv_r = 1.0f / r_new;
    const float innov = y - st->mu[cls];

    float col[5], row[5];
    for (int i = 0; i < 5; ++i) {
        col[i] = p_pred[i][cls];
        row[i] = p_pred[cls][i];
    }
    for (int i = 0; i < 5; ++i) {
        for (int j = 0; j < 5; ++j)
            st->cov[i][j] = p_pred[i][j] - col[i] * row[j] * inv_denom;
    }
    for (int i = 0; i < 5; ++i)
        st->mu[i] += (st->cov[i][cls] * inv_r) * innov;
}

static void sort_small_f32(float *a, int n)
{
    for (int i = 1; i < n; ++i) {
        const float key = a[i];
        int j = i - 1;
        while (j >= 0 && a[j] > key) {
            a[j + 1] = a[j];
            --j;
        }
        a[j + 1] = key;
    }
}

static void stats_update_batch(struct cw_stats *st)
{
    float marks[7], spaces[7];
    int nm = 0, ns = 0;
    for (int i = 0; i < st->batch_len; ++i) {
        const int len = st->batch[i].length;
        if (len > 0 && nm < 7)
            marks[nm++] = cw_logf((float)len);
        else if (len < 0 && ns < 7)
            spaces[ns++] = cw_logf((float)(-len));
    }
    if (nm != 7 || ns != 7)
        return;

    sort_small_f32(marks, 7);
    sort_small_f32(spaces, 7);

    float pref_m[8], pref_s[8];
    pref_m[0] = pref_s[0] = 0.0f;
    for (int i = 0; i < 7; ++i) {
        pref_m[i + 1] = pref_m[i] + marks[i];
        pref_s[i + 1] = pref_s[i] + spaces[i];
    }

    float max_lp = -1e30f;
    float w_sum = 0.0f;
    float m_acc[5] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f};

    for (int n_dit = 0; n_dit <= 7; ++n_dit) {
        const int n_dah = 7 - n_dit;
        const float m0 = n_dit > 0 ? pref_m[n_dit] / (float)n_dit : 0.0f;
        const float m1 = n_dah > 0 ? (pref_m[7] - pref_m[n_dit]) / (float)n_dah : 0.0f;
        int space_idx = 0;
        for (int n_word = 0; n_word <= 5; ++n_word) {
            for (int n_char = 0; n_char < 6 - n_word; ++n_char, ++space_idx) {
                const int n_intra = 7 - n_char - n_word;
                float m[5];
                m[0] = m0;
                m[1] = m1;
                m[2] = n_intra > 0 ? pref_s[n_intra] / (float)n_intra : 0.0f;
                m[3] = n_char > 0 ? (pref_s[n_intra + n_char] - pref_s[n_intra]) / (float)n_char : 0.0f;
                m[4] = n_word > 0 ? (pref_s[7] - pref_s[n_intra + n_char]) / (float)n_word : 0.0f;

                float acc = 0.0f;
                int cnt = 0;
                if (m[0] > 0.0f) { acc += m[0]; ++cnt; }
                if (m[1] > 0.0f) { acc += m[1] - CW_LN3; ++cnt; }
                if (m[2] > 0.0f) { acc += m[2]; ++cnt; }
                if (m[3] > 0.0f) { acc += m[3] - CW_LN3; ++cnt; }
                const float base = cnt > 0 ? acc / (float)cnt : 0.0f;
                if (m[0] == 0.0f) m[0] = base;
                if (m[1] == 0.0f) m[1] = base + CW_LN3;
                if (m[2] == 0.0f) m[2] = base;
                if (m[3] == 0.0f) m[3] = base + CW_LN3;
                if (m[4] == 0.0f) m[4] = base + CW_LN8;

                float quad = 0.0f;
                for (int r = 0; r < 5; ++r) {
                    const float dr = m[r] - cw_init_mu[r];
                    float row_sum = 0.0f;
                    for (int c = 0; c < 5; ++c)
                        row_sum += cw_init_prec[r][c] * (m[c] - cw_init_mu[c]);
                    quad += dr * row_sum;
                }
                const float lp = -0.5f * quad + cw_log_p_mark[n_dit] + cw_log_p_space[space_idx];

                /* Single-pass log-sum-exp prevents float32 underflow at extreme WPM. */
                if (lp > max_lp) {
                    const float scale = (max_lp > -1e20f) ? cw_expf(max_lp - lp) : 0.0f;
                    w_sum *= scale;
                    for (int j = 0; j < 5; ++j)
                        m_acc[j] *= scale;
                    max_lp = lp;
                }
                const float w = cw_expf(lp - max_lp);
                w_sum += w;
                for (int j = 0; j < 5; ++j)
                    m_acc[j] += w * m[j];
            }
        }
    }

    if (w_sum > 0.0f) {
        float saved_mu[5];
        const float inv_w = 1.0f / w_sum;
        for (int j = 0; j < 5; ++j) {
            saved_mu[j] = st->mu[j];
            st->mu[j] = m_acc[j] * inv_w;
        }
        for (int i = 0; i < st->batch_len; ++i)
            stats_calc_class(st, &st->batch[i]);
        for (int j = 0; j < 5; ++j)
            st->mu[j] = saved_mu[j];
    } else {
        for (int i = 0; i < st->batch_len; ++i)
            stats_calc_class(st, &st->batch[i]);
    }

    for (int i = 0; i < st->batch_len; ++i) {
        const int len = st->batch[i].length;
        const int alen = len < 0 ? -len : len;
        stats_kalman_update(st, st->batch[i].cls, cw_logf((float)alen));
    }

    const float min_word_mu = st->mu[3] + CW_LN1_5;
    if (st->mu[4] < min_word_mu)
        st->mu[4] = min_word_mu;
}

static void elem_from_pending(struct cw_elem *dst, const struct cw_pending_elem *src)
{
    dst->length = src->length;
    dst->timestamp = src->timestamp;
    dst->weak = src->weak;
    dst->cls = 0;
    for (int i = 0; i < 5; ++i)
        dst->probs[i] = 0.0f;
}

static int stats_classify(struct cw_stats *st, struct cw_elem *elems, int n_in,
                          struct cw_elem *out_elems, int out_cap)
{
    if (st->first_batch) {
        for (int i = 0; i < n_in; ++i) {
            if (st->pending_len < CW_SKIMMER_PENDING_FIRST) {
                struct cw_pending_elem *p = &st->pending_first[st->pending_len++];
                p->length = elems[i].length;
                p->weak = elems[i].weak;
                p->timestamp = elems[i].timestamp;
            }
        }
    }

    st->updated = 0;
    for (int i = 0; i < n_in; ++i) {
        const struct cw_elem *e = &elems[i];
        if (st->batch_len == 0) {
            st->batch[st->batch_len++] = *e;
        } else {
            const struct cw_elem *prev = &st->batch[st->batch_len - 1];
            if ((prev->length > 0) != (e->length > 0))
                st->batch[st->batch_len++] = *e;
            else
                st->batch[st->batch_len - 1] = *e;
        }
        if (st->batch_len == 14) {
            stats_update_batch(st);
            st->batch_len = 0;
            st->updated = 1;
        }
    }

    st->just_calibrated = (uint8_t)(st->first_batch && st->updated);
    int n_out = 0;
    if (st->just_calibrated) {
        st->first_batch = 0;
        const int take = st->pending_len < out_cap ? st->pending_len : out_cap;
        for (int i = 0; i < take; ++i)
            elem_from_pending(&out_elems[i], &st->pending_first[i]);
        n_out = take;
        st->pending_len = 0;
    } else {
        const int take = n_in < out_cap ? n_in : out_cap;
        for (int i = 0; i < take; ++i)
            out_elems[i] = elems[i];
        n_out = take;
    }

    for (int i = 0; i < n_out; ++i)
        stats_calc_class(st, &out_elems[i]);
    return n_out;
}

/* 50-state Explicit-Duration HMM Viterbi decoder. */
static void extractor_build_table(struct cw_extractor *ex)
{
    float surv = 1.0f;
    for (int k = 1; k <= CW_SKIMMER_MARK_MAX; ++k) {
        const float p = stats_prob_len(&ex->stats, k);
        float stay = surv > 0.0f ? (1.0f - p / surv) : 0.0f;
        if (stay < 0.0f) stay = 0.0f;
        if (stay > 1.0f) stay = 1.0f;
        ex->m_stay[k] = cw_safe_ln(stay);
        ex->m_leave[k] = cw_safe_ln(1.0f - stay);
        surv *= stay;
    }

    surv = 1.0f;
    for (int k = 1; k <= CW_SKIMMER_SPACE_MAX; ++k) {
        const float p = stats_prob_len(&ex->stats, -k);
        float stay = surv > 0.0f ? (1.0f - p / surv) : 0.0f;
        if (stay < 0.0f) stay = 0.0f;
        if (stay > 1.0f) stay = 1.0f;
        ex->s_stay[k] = cw_safe_ln(stay);
        ex->s_leave[k] = cw_safe_ln(1.0f - stay);
        surv *= stay;
    }
}

static void extractor_reset(struct cw_extractor *ex)
{
    stats_reset(&ex->stats);
    ex->pos = 0;
    ex->blocks = 0;
    ex->flush_flag = 0;
    ex->flushed = 0;
    ex->mark_ovf = 0;
    ex->space_ovf = 0;
    ex->best_state = 0;
    for (int k = 0; k <= CW_SKIMMER_MARK_MAX; ++k) {
        ex->m_prob[k] = CW_NEG_INF;
        ex->m_anc[k] = (int16_t)k;
    }
    for (int k = 0; k <= CW_SKIMMER_SPACE_MAX; ++k) {
        ex->s_prob[k] = CW_NEG_INF;
        ex->s_anc[k] = (int16_t)(-k);
    }
    ex->s_prob[1] = 0.0f;
    for (int i = 0; i < CW_SKIMMER_BUF_LEN; ++i) {
        ex->mark_back[i] = 0;
        ex->space_back[i] = 0;
        ex->weak_buf[i] = 0;
    }
    extractor_build_table(ex);
}

static void extractor_viterbi_step(struct cw_extractor *ex, float log_on, float log_off)
{
    int best_m = ex->mark_ovf + CW_SKIMMER_MARK_MAX;
    float best_m_score = ex->m_prob[20] + ex->m_leave[20];
    for (int k = 19; k >= 1; --k) {
        const float sc = ex->m_prob[k] + ex->m_leave[k];
        if (sc > best_m_score) {
            best_m_score = sc;
            best_m = k;
        }
    }
    const int16_t m_anc = ex->m_anc[best_m < CW_SKIMMER_MARK_MAX ? best_m : CW_SKIMMER_MARK_MAX];
    ex->mark_back[25 + ex->pos] = (int16_t)best_m;

    if (ex->m_prob[20] + ex->m_stay[20] <= ex->m_prob[19] + ex->m_stay[19]) {
        ex->m_prob[20] = ex->m_prob[19] + ex->m_stay[19] + log_on;
        ex->m_anc[20] = ex->m_anc[19];
        ex->mark_ovf = 0;
    } else {
        ex->m_prob[20] = ex->m_prob[20] + ex->m_stay[20] + log_on;
        ++ex->mark_ovf;
    }
    for (int k = 19; k >= 2; --k) {
        ex->m_prob[k] = ex->m_prob[k - 1] + ex->m_stay[k - 1] + log_on;
        ex->m_anc[k] = ex->m_anc[k - 1];
    }

    int best_s = ex->space_ovf + CW_SKIMMER_SPACE_MAX;
    float best_s_score = ex->s_prob[30] + ex->s_leave[30];
    for (int k = 29; k >= 1; --k) {
        const float sc = ex->s_prob[k] + ex->s_leave[k];
        if (sc > best_s_score) {
            best_s_score = sc;
            best_s = k;
        }
    }
    const int16_t s_anc = ex->s_anc[best_s < CW_SKIMMER_SPACE_MAX ? best_s : CW_SKIMMER_SPACE_MAX];
    ex->space_back[25 + ex->pos] = (int16_t)(-best_s);

    if (ex->s_prob[30] + ex->s_stay[30] <= ex->s_prob[29] + ex->s_stay[29]) {
        ex->s_prob[30] = ex->s_prob[29] + ex->s_stay[29] + log_off;
        ex->s_anc[30] = ex->s_anc[29];
        ex->space_ovf = 0;
    } else {
        ex->s_prob[30] = ex->s_prob[30] + ex->s_stay[30] + log_off;
        ++ex->space_ovf;
    }
    for (int k = 29; k >= 2; --k) {
        ex->s_prob[k] = ex->s_prob[k - 1] + ex->s_stay[k - 1] + log_off;
        ex->s_anc[k] = ex->s_anc[k - 1];
    }

    ex->m_prob[1] = best_s_score + log_on;
    ex->m_anc[1] = s_anc;
    ex->s_prob[1] = best_m_score + log_off;
    ex->s_anc[1] = m_anc;
}

static int extractor_traceback(struct cw_extractor *ex, int32_t frame_idx,
                               struct cw_elem *out_rev, int cap)
{
    int best_st = 1;
    float best_sc = ex->m_prob[1];
    for (int k = 2; k <= CW_SKIMMER_MARK_MAX; ++k) {
        if (ex->m_prob[k] > best_sc) {
            best_sc = ex->m_prob[k];
            best_st = k;
        }
    }
    for (int k = 1; k <= CW_SKIMMER_SPACE_MAX; ++k) {
        if (ex->s_prob[k] > best_sc) {
            best_sc = ex->s_prob[k];
            best_st = -k;
        }
    }

    int idx;
    if (!ex->flush_flag) {
        const int anc = best_st > 0 ? ex->m_anc[best_st] : ex->s_anc[-best_st];
        ex->best_state = anc;
        idx = 25 - (anc < 0 ? -anc : anc);
    } else {
        int anc = best_st;
        if (best_st == CW_SKIMMER_MARK_MAX)
            anc += ex->mark_ovf;
        else if (best_st == -CW_SKIMMER_SPACE_MAX)
            anc -= ex->space_ovf;
        ex->best_state = anc;
        idx = 50 - (anc < 0 ? -anc : anc);
    }

    int count = 0;
    int cur = ex->best_state;
    while (idx >= 0 && count < cap) {
        const int val = (cur < 1) ? ex->mark_back[idx] : ex->space_back[idx];
        if (val == 0)
            break;
        const int dur = val < 0 ? -val : val;
        int lo = idx - dur + 1;
        if (lo < 0)
            lo = 0;
        uint8_t weak = 0;
        for (int j = lo; j <= idx; ++j) {
            if (ex->weak_buf[j]) {
                weak = 1;
                break;
            }
        }
        struct cw_elem *el = &out_rev[count++];
        el->length = (int16_t)val;
        el->timestamp = frame_idx - 50 + idx;
        el->weak = weak;
        el->cls = 0;
        for (int j = 0; j < 5; ++j)
            el->probs[j] = 0.0f;
        cur = val;
        idx -= dur;
    }

    /* Reverse into chronological order */
    for (int i = 0; i < count / 2; ++i) {
        const struct cw_elem tmp = out_rev[i];
        out_rev[i] = out_rev[count - 1 - i];
        out_rev[count - 1 - i] = tmp;
    }

    if (!ex->flush_flag) {
        for (int k = 1; k <= CW_SKIMMER_MARK_MAX; ++k)
            ex->m_prob[k] = (ex->m_anc[k] == ex->best_state) ? (ex->m_prob[k] - best_sc) : CW_NEG_INF;
        for (int k = 1; k <= CW_SKIMMER_SPACE_MAX; ++k)
            ex->s_prob[k] = (ex->s_anc[k] == ex->best_state) ? (ex->s_prob[k] - best_sc) : CW_NEG_INF;
    } else {
        for (int k = 1; k <= CW_SKIMMER_MARK_MAX; ++k)
            ex->m_prob[k] = CW_NEG_INF;
        for (int k = 1; k <= CW_SKIMMER_SPACE_MAX; ++k)
            ex->s_prob[k] = CW_NEG_INF;
        if (best_st < 1)
            ex->s_prob[-best_st] = 0.0f;
        else
            ex->m_prob[best_st] = 0.0f;
        ex->flushed = 1;
        ex->flush_flag = 0;
        ex->blocks = 0;
    }

    return count;
}

static void extractor_shift_window(struct cw_extractor *ex)
{
    for (int k = 1; k <= CW_SKIMMER_MARK_MAX; ++k)
        ex->m_anc[k] = (int16_t)k;
    ex->m_anc[20] = (int16_t)(ex->mark_ovf + CW_SKIMMER_MARK_MAX);
    for (int k = 1; k <= CW_SKIMMER_SPACE_MAX; ++k)
        ex->s_anc[k] = (int16_t)(-k);
    ex->s_anc[30] = (int16_t)(-(ex->space_ovf + CW_SKIMMER_SPACE_MAX));

    for (int i = 0; i < 25; ++i) {
        ex->mark_back[i] = ex->mark_back[25 + i];
        ex->space_back[i] = ex->space_back[25 + i];
        ex->weak_buf[i] = ex->weak_buf[25 + i];
    }
}

static int extractor_process(struct cw_extractor *ex, float p_on, uint8_t weak_flag,
                             int32_t frame_idx, struct cw_elem *out_elems, int cap)
{
    ex->weak_buf[25 + ex->pos] = weak_flag;
    extractor_viterbi_step(ex, cw_safe_ln(p_on), cw_safe_ln(1.0f - p_on));

    ++ex->pos;
    ex->flushed = 0;
    int count = 0;
    if (ex->pos == CW_SKIMMER_BLOCK_LEN) {
        if (ex->blocks == 1)
            count = extractor_traceback(ex, frame_idx, out_elems, cap);
        else
            ++ex->blocks;
        extractor_shift_window(ex);
        ex->pos = 0;
    }
    return count;
}

/* 64-entry Morse lookup + bounded midpoint-outward recursive split. */
static const struct cw_morse_entry *morse_lookup(const uint8_t *dots, int len)
{
    if (len < 1 || len > 8)
        return NULL;
    uint8_t bits = 0;
    for (int i = 0; i < len; ++i) {
        if (dots[i])
            bits |= (uint8_t)(1u << i);
    }
    for (int i = 0; i < CW_MORSE_COUNT; ++i) {
        if (cw_morse_table[i].len == len && cw_morse_table[i].bits == bits)
            return &cw_morse_table[i];
    }
    return NULL;
}

static int append_entry(char *out, int pos, int cap, const struct cw_morse_entry *e)
{
    if (pos < cap)
        out[pos++] = e->text[0];
    if (e->text[1] && pos < cap)
        out[pos++] = e->text[1];
    return pos;
}

static int morse_split_decode(const uint8_t *dots, int n, char *out, int cap,
                              int depth, int *budget)
{
    if (n <= 0 || cap <= 0 || *budget <= 0)
        return 0;
    --(*budget);
    const struct cw_morse_entry *hit = morse_lookup(dots, n);
    if (hit)
        return append_entry(out, 0, cap, hit);
    if (depth >= 4 || n <= 1)
        return 0;

    const int mid = (n % 2 == 0) ? (n / 2) : (n / 2 + 1);
    for (int d = 0; d < mid; ++d) {
        const int splits[2] = { mid + d, mid - d };
        for (int s = 0; s < 2; ++s) {
            const int sp = splits[s];
            if (sp <= 0 || sp >= n)
                continue;
            const struct cw_morse_entry *l = morse_lookup(dots, sp);
            const struct cw_morse_entry *r = morse_lookup(dots + sp, n - sp);
            if (l && r) {
                int p = append_entry(out, 0, cap, l);
                return append_entry(out, p, cap, r);
            }
        }
        for (int s = 0; s < 2; ++s) {
            const int sp = splits[s];
            if (sp <= 0 || sp >= n)
                continue;
            char lbuf[16], rbuf[16];
            const int nl = morse_split_decode(dots, sp, lbuf, (int)sizeof(lbuf), depth + 1, budget);
            if (nl <= 0)
                continue;
            const int nr = morse_split_decode(dots + sp, n - sp, rbuf, (int)sizeof(rbuf), depth + 1, budget);
            if (nr <= 0)
                continue;
            int p = 0;
            for (int i = 0; i < nl && p < cap; ++i)
                out[p++] = lbuf[i];
            for (int i = 0; i < nr && p < cap; ++i)
                out[p++] = rbuf[i];
            return p;
        }
    }
    return 0;
}

static void morse_reset(struct cw_morse_dec *dec)
{
    dec->count = 0;
}

static int morse_emit_chunk(const struct cw_elem *chunk, int chunk_len,
                            const struct cw_elem *trailing_space,
                            struct cw_char *out_chars, int out_cap)
{
    uint8_t dots[32];
    int nd = 0;
    uint8_t weak = 0;
    int32_t last_ts = 0;

    for (int i = 0; i < chunk_len; ++i) {
        if (chunk[i].cls == 0 || chunk[i].cls == 1) {
            if (nd < (int)sizeof(dots))
                dots[nd++] = chunk[i].cls;
            if (chunk[i].weak)
                weak = 1;
            last_ts = chunk[i].timestamp;
        }
    }
    if (!nd)
        return 0;

    char text[24];
    int m = 0;
    const struct cw_morse_entry *hit = morse_lookup(dots, nd);
    if (hit)
        m = append_entry(text, 0, (int)sizeof(text), hit);
    else if (nd <= 20) {
        int split_budget = 64;
        m = morse_split_decode(dots, nd, text, (int)sizeof(text), 0, &split_budget);
    }
    if (!m) {
        text[0] = '*';
        m = 1;
    }

    float p_word;
    if (!trailing_space || trailing_space->length < -150) {
        p_word = 2.0f;
    } else {
        const float p3 = trailing_space->probs[3];
        const float p4 = trailing_space->probs[4];
        p_word = p4 / (1e-12f + p3 + p4);
    }

    int emitted = 0;
    for (int i = 0; i < m && emitted < out_cap; ++i) {
        char ch = text[i];
        if (ch >= 'a' && ch <= 'z')
            ch = (char)(ch - ('a' - 'A'));
        struct cw_char *c = &out_chars[emitted++];
        c->ch = ch;
        c->word_type = 0;
        c->weak = weak;
        c->break_kind = 0;
        c->p_word = (i == m - 1) ? p_word : 0.001f;
        c->timestamp = last_ts - m + (i + 1);
    }
    return emitted;
}

static int morse_process(struct cw_morse_dec *dec, const struct cw_elem *elems, int n_elems,
                         uint8_t flush, struct cw_char *out_chars, int out_cap)
{
    int emitted = 0;
    for (int i = 0; i < n_elems; ++i) {
        const struct cw_elem *e = &elems[i];
        if (e->cls == 3 || e->cls == 4) {
            if (dec->count > 0) {
                emitted += morse_emit_chunk(dec->pending, dec->count, e,
                                            out_chars + emitted, out_cap - emitted);
                dec->count = 0;
            }
        } else {
            if (dec->count < CW_SKIMMER_PENDING_ELEMS)
                dec->pending[dec->count++] = *e;
        }
    }
    if (flush && dec->count > 0) {
        emitted += morse_emit_chunk(dec->pending, dec->count, NULL,
                                    out_chars + emitted, out_cap - emitted);
        dec->count = 0;
    }
    return emitted;
}

/* Second-layer 26-char sliding-window WFST word segmenter. */
static void seg_set_root_zero(struct cw_segmenter *seg)
{
    for (int i = 0; i < CW_WFST_CHAR_NODES; ++i)
        seg->c_score[i] = CW_NEG_INF;
    for (int i = 0; i < CW_WFST_BND_NODES; ++i)
        seg->b_score[i] = CW_NEG_INF;
    seg->b_score[CW_WFST_ROOT_IDX] = 0.0f;
}

static void seg_reset(struct cw_segmenter *seg)
{
    seg_set_root_zero(seg);
    for (int i = 0; i < CW_WFST_CHAR_NODES; ++i)
        seg->c_len[i] = 0;
    for (int i = 0; i < CW_WFST_BND_NODES; ++i) {
        seg->b_len[i] = 0;
        seg->b_wt[i] = 0;
    }
    seg->win_len = 0;
    seg->has_pending_repeat = 0;
    seg->rep_len = 0;
    seg->rep_wt = 0;
    for (int i = 0; i < 128; ++i)
        seg->emit[i] = CW_NEG_INF;
}

static void seg_calc_emissions(struct cw_segmenter *seg, char ch)
{
    for (int i = 0x23; i < 0x5d; ++i)
        seg->emit[i] = CW_NEG_INF;
    unsigned c = (uint8_t)ch;
    if (c >= 'a' && c <= 'z')
        c -= 0x20u;
    if (c < 128u)
        seg->emit[c] = 0.0f;
    if (c >= '0' && c <= '9') {
        seg->emit[(uint8_t)'#'] = -2.303000f;
        seg->emit[(uint8_t)'*'] = -5.303000f;
    } else if (c >= 'A' && c <= 'Z') {
        seg->emit[(uint8_t)'@'] = -3.258000f;
        seg->emit[(uint8_t)'*'] = -3.738000f;
    } else {
        seg->emit[(uint8_t)'+'] = -2.303000f;
    }
}

static float seg_break_score(float p_word)
{
    if (p_word == 2.0f)
        return 100.0f;
    if (p_word == 0.0f)
        return CW_NEG_INF;
    const float p = 0.5f * (cw_tanhf((p_word - 0.5f) * 6.0f) + 1.0f);
    return cw_logf(1e-5f + p) - cw_logf(1e-5f + (1.0f - p));
}

static void seg_step_chars(struct cw_skimmer *sk, struct cw_segmenter *seg)
{
    seg_calc_emissions(seg, seg->window[seg->win_len - 1].ch);
    seg->b_len[CW_WFST_ROOT_IDX] = 0;
    float *new_sc = sk->wfst_tmp_sc;
    uint8_t *new_len = sk->wfst_tmp_len;
    const float *c_sc = seg->c_score;
    const uint8_t *c_ln = seg->c_len;
    const float *b_sc = seg->b_score;
    const uint8_t *b_ln = seg->b_len;

    for (int i = 0; i < CW_WFST_CHAR_NODES; ++i) {
        const struct cw_wfst_char_node *nd = &cw_wfst_chars[i];
        const uint16_t sp = nd->src_packed;
        const uint16_t idx = sp & 0x7fffu;
        const float lw = (float)nd->log_w_q10 * (1.0f / 1024.0f);
        float cand;
        uint8_t clen;
        if (sp & 0x8000u) {
            cand = b_sc[idx] + lw;
            clen = (uint8_t)(b_ln[idx] + 1u);
        } else {
            cand = c_sc[idx] + lw;
            clen = (uint8_t)(c_ln[idx] + 1u);
        }
        new_sc[i] = cand + seg->emit[nd->ch];
        new_len[i] = clen;
    }
    for (int i = 0; i < CW_WFST_CHAR_NODES; ++i) {
        seg->c_score[i] = new_sc[i];
        seg->c_len[i] = new_len[i];
    }
}

static void seg_step_boundaries(struct cw_segmenter *seg)
{
    for (int i = 0; i < CW_WFST_BND_NODES; ++i) {
        const uint16_t start = cw_wfst_bnd_off[i];
        const uint16_t end = cw_wfst_bnd_off[i + 1];
        float best = -1e30f;
        uint8_t blen = 0;
        uint8_t bwt = 0;
        for (uint16_t e = start; e < end; ++e) {
            const uint16_t sp = cw_wfst_bnd_edges[e].src_packed;
            const uint16_t idx = sp & 0x7fffu;
            const float lw = (float)cw_wfst_bnd_edges[e].log_w_q10 * (1.0f / 1024.0f);
            if (sp & 0x8000u) {
                const float cand = seg->b_score[idx] + lw;
                if (cand > best) {
                    best = cand;
                    blen = seg->b_len[idx];
                    bwt = seg->b_wt[idx];
                }
            } else {
                const float cand = seg->c_score[idx] + lw;
                if (cand > best) {
                    best = cand;
                    blen = seg->c_len[idx];
                    bwt = cw_wfst_chars[idx].word_type;
                }
            }
        }
        seg->b_score[i] = best;
        seg->b_len[i] = blen;
        seg->b_wt[i] = bwt;
    }
    seg->b_score[CW_WFST_ROOT_IDX] += seg_break_score(seg->window[seg->win_len - 1].p_word);
}

static void seg_force_repeat_split(struct cw_segmenter *seg, char next_ch)
{
    const int last_idx = (int)seg->win_len - 1;
    const int prev_idx = last_idx - (int)seg->rep_len;
    if (next_ch != 0 && prev_idx + 1 >= 0 && prev_idx + 1 < (int)seg->win_len) {
        if (seg->window[prev_idx + 1].ch == next_ch) {
            seg->has_pending_repeat = 0;
            return;
        }
    }
    seg_set_root_zero(seg);
    seg->back_len[last_idx] = seg->rep_len;
    seg->back_wt[last_idx] = seg->rep_wt;
    if (prev_idx >= 0) {
        seg->back_len[prev_idx] = seg->rep_len;
        seg->back_wt[prev_idx] = seg->rep_wt;
    }
    seg->has_pending_repeat = 0;
}

static void seg_check_repeat_word(struct cw_segmenter *seg)
{
    const int n = seg->win_len;
    const int max_k = (n / 2) < 10 ? (n / 2) : 10;
    int rep_k = 0;
    for (int k = 4; k <= max_k; ++k) {
        int match = 1;
        for (int i = 1; i <= k; ++i) {
            if (seg->window[n - i].ch != seg->window[n - k - i].ch) {
                match = 0;
                break;
            }
        }
        if (match) {
            rep_k = k;
            break;
        }
    }
    if (!rep_k)
        return;
    if (n > 2 * rep_k && seg->window[n - 2 * rep_k - 1].ch == seg->window[n - 1].ch)
        return;
    for (int i = 2; i <= rep_k; ++i) {
        if (seg->window[n - i].break_kind != 0 && seg->window[n - rep_k - i].break_kind != 0)
            return;
    }

    uint8_t best_len = 0, best_wt = 0;
    float best_sc = CW_NEG_INF;
    const uint16_t start = cw_wfst_bnd_off[CW_WFST_ROOT_IDX];
    const uint16_t end = cw_wfst_bnd_off[CW_WFST_ROOT_IDX + 1];
    for (uint16_t e = start; e < end; ++e) {
        const uint16_t sp = cw_wfst_bnd_edges[e].src_packed;
        const uint16_t idx = sp & 0x7fffu;
        const float lw = (float)cw_wfst_bnd_edges[e].log_w_q10 * (1.0f / 1024.0f);
        uint8_t wlen, wwt;
        float sc;
        if (sp & 0x8000u) {
            wlen = seg->b_len[idx];
            wwt = seg->b_wt[idx];
            sc = seg->b_score[idx] + lw;
        } else {
            wlen = seg->c_len[idx];
            wwt = cw_wfst_chars[idx].word_type;
            sc = seg->c_score[idx] + lw;
        }
        if (wlen == rep_k && wwt != 0 && wwt != 2 && wwt != 3 && sc > best_sc) {
            best_sc = sc;
            best_len = wlen;
            best_wt = wwt;
        }
    }

    if (best_sc > CW_NEG_INF) {
        seg->has_pending_repeat = 1;
        seg->rep_len = best_len;
        seg->rep_wt = best_wt;
        if (seg->window[n - 1].p_word == 2.0f)
            seg_force_repeat_split(seg, 0);
    }
}

static void seg_backtrack(struct cw_segmenter *seg)
{
    const int n = seg->win_len;
    if (!n)
        return;

    uint8_t cur_len, cur_wt;
    float norm_sc;
    if (seg->window[n - 1].p_word == 2.0f) {
        seg_set_root_zero(seg);
        cur_len = seg->b_len[CW_WFST_ROOT_IDX];
        cur_wt = seg->b_wt[CW_WFST_ROOT_IDX];
        norm_sc = seg->b_score[CW_WFST_ROOT_IDX];
    } else {
        int best_idx = 0;
        float best_v = seg->c_score[0];
        for (int i = 1; i < CW_WFST_CHAR_NODES; ++i) {
            if (seg->c_score[i] > best_v) {
                best_v = seg->c_score[i];
                best_idx = i;
            }
        }
        cur_len = seg->c_len[best_idx];
        cur_wt = cw_wfst_chars[best_idx].word_type;
        norm_sc = best_v;
    }

    int i = n - 1;
    while (i >= 0) {
        seg->window[i].word_type = cur_wt;
        seg->window[i].break_kind = (uint8_t)(seg->window[i].p_word == 2.0f ? 2 : 1);
        const int step = cur_len >= 1 ? (int)cur_len : 1;
        int lo = i - step + 1;
        if (lo < 0)
            lo = 0;
        for (int j = i - 1; j >= lo; --j) {
            seg->window[j].word_type = cur_wt;
            seg->window[j].break_kind = 0;
        }
        i -= step;
        if (i < 0)
            break;
        cur_len = seg->back_len[i];
        cur_wt = seg->back_wt[i];
    }

    for (int k = 0; k < CW_WFST_CHAR_NODES; ++k) {
        float sc = seg->c_score[k] - norm_sc;
        seg->c_score[k] = sc < CW_NEG_INF ? CW_NEG_INF : sc;
    }
    for (int k = 0; k < CW_WFST_BND_NODES; ++k) {
        float sc = seg->b_score[k] - norm_sc;
        seg->b_score[k] = sc < CW_NEG_INF ? CW_NEG_INF : sc;
    }
}

static void seg_process(struct cw_skimmer *sk, struct cw_segmenter *seg,
                        const struct cw_char *chars, int n_chars)
{
    for (int i = 0; i < n_chars; ++i) {
        if (seg->has_pending_repeat)
            seg_force_repeat_split(seg, chars[i].ch);
        if (seg->win_len >= CW_SKIMMER_WFST_WIN) {
            for (int k = 0; k < CW_SKIMMER_WFST_WIN - 1; ++k) {
                seg->window[k] = seg->window[k + 1];
                seg->back_len[k] = seg->back_len[k + 1];
                seg->back_wt[k] = seg->back_wt[k + 1];
            }
            seg->win_len = CW_SKIMMER_WFST_WIN - 1;
        }
        const int idx = seg->win_len++;
        seg->window[idx] = chars[i];
        seg->back_len[idx] = 0;
        seg->back_wt[idx] = 0;

        seg_step_chars(sk, seg);
        seg_step_boundaries(seg);
        seg_check_repeat_word(seg);
        seg->back_len[idx] = seg->b_len[CW_WFST_ROOT_IDX];
        seg->back_wt[idx] = seg->b_wt[CW_WFST_ROOT_IDX];
    }
    seg_backtrack(seg);
}

static void seg_flush(struct cw_segmenter *seg)
{
    if (seg->win_len > 0 && seg->window[seg->win_len - 1].p_word != 2.0f) {
        seg->window[seg->win_len - 1].p_word = 2.0f;
        seg_backtrack(seg);
    }
}

/* Channel message buffer + 1024-pt Real FFT + multi-channel scheduler. */
static void channel_put_message(struct cw_channel *ch)
{
    const struct cw_segmenter *seg = &ch->segmenter;
    if (!seg->win_len)
        return;
    const int32_t cut_ts = seg->window[0].timestamp;
    while (ch->msg_count > 0 && ch->msg_chars[ch->msg_count - 1].timestamp >= cut_ts)
        --ch->msg_count;

    const int avail = CW_SKIMMER_MSG_CAP - (int)ch->msg_count;
    if (avail < (int)seg->win_len) {
        const int need = (int)seg->win_len - avail;
        int drop = need;
        /* Prefer dropping at an earlier break boundary so words stay intact. */
        for (int i = need; i < (int)ch->msg_count; ++i) {
            if (ch->msg_chars[i - 1].break_kind != 0) {
                drop = i;
                break;
            }
        }
        if (drop > (int)ch->msg_count)
            drop = (int)ch->msg_count;
        for (int i = 0; i < drop; ++i) {
            if (ch->msg_chars[i].break_kind == 2) {
                ch->msg_drop_cols = 0;
            } else {
                ++ch->msg_drop_cols;
                if (ch->msg_chars[i].break_kind == 1)
                    ++ch->msg_drop_cols;
            }
        }
        const int remain = (int)ch->msg_count - drop;
        for (int i = 0; i < remain; ++i)
            ch->msg_chars[i] = ch->msg_chars[drop + i];
        ch->msg_count = (uint8_t)remain;
    }

    for (int i = 0; i < (int)seg->win_len && ch->msg_count < CW_SKIMMER_MSG_CAP; ++i)
        ch->msg_chars[ch->msg_count++] = seg->window[i];
}

static void channel_record_finished_segments(struct cw_skimmer *sk, struct cw_channel *ch)
{
    for (int i = 0; i < (int)ch->msg_count; ++i) {
        const struct cw_char *c = &ch->msg_chars[i];
        if (c->break_kind != 2)
            continue;
        int found = 0;
        const unsigned check = ch->seg_end_count <= CW_SKIMMER_TIME_SLOTS
                             ? ch->seg_end_count : CW_SKIMMER_TIME_SLOTS;
        for (unsigned k = 0; k < check; ++k) {
            if (ch->seg_end_ts[k] == c->timestamp) {
                found = 1;
                break;
            }
        }
        if (!found) {
            const unsigned slot = ch->seg_end_write % CW_SKIMMER_TIME_SLOTS;
            ch->seg_end_ts[slot] = c->timestamp;
            ch->seg_end_time[slot] = CW_TIME_UNSET;
            ch->seg_end_write = (uint8_t)((slot + 1u) % CW_SKIMMER_TIME_SLOTS);
            if (ch->seg_end_count < CW_SKIMMER_TIME_SLOTS)
                ++ch->seg_end_count;
            sk->need_time = 1;
        }
    }
}

static uint16_t channel_lookup_end_time(const struct cw_channel *ch, int32_t ts)
{
    const unsigned cnt = ch->seg_end_count <= CW_SKIMMER_TIME_SLOTS
                       ? ch->seg_end_count : CW_SKIMMER_TIME_SLOTS;
    for (unsigned k = 0; k < cnt; ++k) {
        if (ch->seg_end_ts[k] == ts)
            return ch->seg_end_time[k];
    }
    return CW_TIME_UNKNOWN;
}

static void channel_init(struct cw_channel *ch, int ibin, uint32_t id, uint8_t preferred)
{
    cw_zero(ch, sizeof(*ch));
    ch->used = 1;
    ch->state = 0;
    ch->id = id;
    ch->history_lag = preferred ? 0 : 15;
    ch->is_preferred = preferred;
    ch->p_on = 0.003f;
    slide11_max_reset(&ch->noise_max);
    slide51_min_reset(&ch->noise_min);
    matcher_reset(&ch->matcher, ibin);
    envelope_reset(&ch->envelope);
    extractor_reset(&ch->extractor);
    morse_reset(&ch->decoder);
    seg_reset(&ch->segmenter);
}

static int channel_snr(const struct cw_channel *ch)
{
    const float v = ch->avg_sig_pow >= 1.0f ? ch->avg_sig_pow : 1.0f;
    const float db = 10.0f * (cw_logf(v) * 0.4342944819f);
    return cw_roundf_i(db) - 10;
}

static void channel_update_lifecycle(struct cw_skimmer *sk, struct cw_channel *ch)
{
    const uint8_t st = ch->state;
    const uint8_t act = ch->envelope.active[1];
    if (st == 0) {
        if (!ch->extractor.stats.first_batch) {
            ch->state = 1;
            ch->timer = 0;
        } else if (act == ch->last_active) {
            ++ch->timer;
            if (ch->timer > 500 && !ch->is_preferred) {
                if (ch->last_active) {
                    /* Steady unkeyed carrier / birdie -> kill and mask +/-2 bins */
                    ch->state = 3;
                    int lo = ch->matcher.ibin - 2;
                    int hi = ch->matcher.ibin + 2;
                    if (lo < 0) lo = 0;
                    if (hi >= CW_SKIMMER_N_BINS) hi = CW_SKIMMER_N_BINS - 1;
                    for (int b = lo; b <= hi; ++b)
                        sk->birdie_mask[b] = 1;
                } else {
                    ch->state = 2;
                }
                ch->timer = 0;
            }
        } else {
            ch->last_active = act;
            ch->timer = 0;
        }
    } else if (st == 1) {
        if (!ch->has_new_chars) {
            ++ch->timer;
            if (ch->timer > 9000 && !ch->is_preferred)
                ch->state = 3;
        } else {
            ch->timer = 0;
        }
    } else if (st == 2) {
        if (ch->is_preferred) {
            ch->state = 1;
            ch->timer = 0;
        } else if (!act) {
            ++ch->timer;
            if (ch->timer > 200)
                ch->state = 3;
        } else {
            ch->timer = 0;
        }
    }
}

static void channel_spectrum_arrived(struct cw_skimmer *sk, struct cw_channel *ch,
                                     const float *spec, float noise_in, int32_t frame_idx)
{
    ch->has_new_chars = 0;
    matcher_track_freq(&ch->matcher, sk->peak_ratio);

    const float v = slide51_min_proc(&ch->noise_min, slide11_max_proc(&ch->noise_max, noise_in));
    ch->noise_ema = (ch->noise_ema == 0.0f) ? noise_in : (0.9f * ch->noise_ema + 0.1f * v);

    const int cur_bin = ch->matcher.ibin;
    const float cur_p = spec[cur_bin];
    ch->peak_spec = 0.99f * ch->peak_spec;
    if (cur_p > ch->peak_spec)
        ch->peak_spec = cur_p;
    const float guard = ch->peak_spec * 1e-5f;
    const float eff_noise = guard > ch->noise_ema ? guard : ch->noise_ema;

    matcher_process(&ch->matcher, spec, eff_noise);
    envelope_process(&ch->envelope, ch->matcher.fc, ch->matcher.f10);

    if (!ch->extractor.flushed || ch->envelope.active[1]) {
        if (!ch->envelope.active[1]) {
            ch->p_on = 0.003f;
        } else {
            const float thr = ch->envelope.final_thr[1];
            const float rc = ch->envelope.raw_contrast[1] > 0.3f ? ch->envelope.raw_contrast[1] : 0.3f;
            const float amp = ch->envelope.amp[1] > 0.3f ? ch->envelope.amp[1] : 0.3f;
            ch->p_on = 0.5f * (cw_sigmoid(rc - thr) + cw_sigmoid(amp - thr));
        }

        if (ch->p_on > 0.8f) {
            const float a = ch->envelope.amp[1];
            ch->avg_sig_pow = ((float)ch->sig_cnt * ch->avg_sig_pow + a * a) / (float)(ch->sig_cnt + 1);
            if (ch->sig_cnt < 4096)
                ++ch->sig_cnt;
        }

        ch->extractor.flush_flag = (uint8_t)(!ch->envelope.active[1]);
        const uint8_t weak_flag = (uint8_t)(ch->envelope.mean71[1] < 2.0f);

        struct cw_elem raw_elems[26];
        struct cw_elem cls_elems[CW_SKIMMER_PENDING_FIRST];
        const int n_raw = extractor_process(&ch->extractor, ch->p_on, weak_flag,
                                            frame_idx, raw_elems, 26);
        int n_cls = 0;
        if (n_raw > 0) {
            n_cls = stats_classify(&ch->extractor.stats, raw_elems, n_raw,
                                   cls_elems, CW_SKIMMER_PENDING_FIRST);
            if (ch->extractor.flushed)
                stats_widen(&ch->extractor.stats);
            if (ch->extractor.stats.updated)
                extractor_build_table(&ch->extractor);
        }

        if (n_cls > 0 && ch->extractor.stats.just_calibrated)
            morse_reset(&ch->decoder);

        struct cw_char chars[CW_SKIMMER_PENDING_FIRST];
        int n_chars = 0;
        if (n_cls > 0 || ch->extractor.flushed) {
            n_chars = morse_process(&ch->decoder, cls_elems, n_cls,
                                    ch->extractor.flushed, chars, CW_SKIMMER_PENDING_FIRST);
        }

        if (!ch->extractor.stats.first_batch) {
            if (n_chars > 0)
                seg_process(sk, &ch->segmenter, chars, n_chars);
            if (ch->extractor.flushed)
                seg_flush(&ch->segmenter);
            if (n_chars > 0 || ch->extractor.flushed) {
                channel_put_message(ch);
                channel_record_finished_segments(sk, ch);
                ch->has_new_chars = 1;
                ch->last_char_frame = frame_idx;
            }
        }
    }

    channel_update_lifecycle(sk, ch);
}

/* 1024-pt Real FFT using packed 512-pt radix-2 DIT FFT + cached quarter-wave cosine table. */
static inline float cw_cos1024(int idx)
{
    const unsigned k = (unsigned)idx & 1023u;
    if (k <= 256u)
        return cw_cos_qtr[k];
    if (k <= 512u)
        return -cw_cos_qtr[512u - k];
    if (k <= 768u)
        return -cw_cos_qtr[k - 512u];
    return cw_cos_qtr[1024u - k];
}

/* Keep the 4 KiB FFT scratch on the cached worker stack and noinline so its
   frame is released before channel_spectrum_arrived runs. */
__attribute__((noinline))
static void rfft1024_power(const struct cw_skimmer *sk, float *spec)
{
    float buf[CW_SKIMMER_FFT_N];
    const int n = CW_SKIMMER_FFT_N;
    const int n_half = n / 2;
    const uint32_t split = sk->ring_pos;
    for (int i = 0; i < n; ++i) {
        const uint32_t ri = (split + (uint32_t)i) & (CW_SKIMMER_FFT_N - 1);
        const int wi = i <= n_half ? i : (n - i);
        buf[i] = sk->ring[ri] * sk->win_half[wi];
    }

    const int n_c = n_half; /* 512 */

    /* Bit-reversal permutation over 512 complex points (9 bits) */
    for (int i = 0; i < n_c; ++i) {
        int r = 0, v = i;
        for (int b = 0; b < 9; ++b) {
            r = (r << 1) | (v & 1);
            v >>= 1;
        }
        if (i < r) {
            const float tr = buf[2 * i], ti = buf[2 * i + 1];
            buf[2 * i] = buf[2 * r];
            buf[2 * i + 1] = buf[2 * r + 1];
            buf[2 * r] = tr;
            buf[2 * r + 1] = ti;
        }
    }

    /* 512-pt radix-2 complex FFT stages */
    for (int half = 1; half < n_c; half <<= 1) {
        const int step = half << 1;
        const int tw_step = 512 / half;
        for (int start = 0; start < n_c; start += step) {
            for (int j = 0; j < half; ++j) {
                const int idx = (j * tw_step) & 1023;
                const float wr = cw_cos1024(idx);
                const float wi = -cw_cos1024(idx - 256);
                const int p = 2 * (start + j);
                const int q = p + 2 * half;
                const float qr = buf[q], qi = buf[q + 1];
                const float tr = wr * qr - wi * qi;
                const float ti = wr * qi + wi * qr;
                buf[q] = buf[p] - tr;
                buf[q + 1] = buf[p + 1] - ti;
                buf[p] += tr;
                buf[p + 1] += ti;
            }
        }
    }

    /* Unpack real-FFT bins 0..383 and compute power spectrum */
    const float dc = buf[0] + buf[1];
    spec[0] = dc * dc;
    for (int k = 1; k < CW_SKIMMER_N_BINS; ++k) {
        const int m = n_c - k;
        const float zkr = buf[2 * k], zki = buf[2 * k + 1];
        const float zmr = buf[2 * m], zmi = buf[2 * m + 1];
        const float e_re = 0.5f * (zkr + zmr);
        const float e_im = 0.5f * (zki - zmi);
        const float o_re = 0.5f * (zki + zmi);
        const float o_im = 0.5f * (zmr - zkr);
        const float wr = cw_cos1024(k);
        const float wi = cw_cos1024(k - 256);
        const float x_re = e_re + (wr * o_re + wi * o_im);
        const float x_im = e_im + (wr * o_im - wi * o_re);
        spec[k] = x_re * x_re + x_im * x_im;
    }
}

/* Adaptive noise floor supporting flat AWGN, narrow CW IF filters, and clean synthetic audio. */
static float compute_global_median(const float *spec)
{
    float s[64];
    /* Sample 64 bins uniformly across 152..4195 Hz (stride ~5.4 bins) */
    for (int i = 0; i < 64; ++i) {
        const int bin = CW_SKIMMER_LO_BIN + (i * (CW_SKIMMER_HI_BIN - CW_SKIMMER_LO_BIN)) / 63;
        s[i] = spec[bin];
    }
    sort_small_f32(s, 64);
    float med = 0.5f * (s[31] + s[32]);
    return med < 1e-12f ? 1e-12f : med;
}

static float compute_channel_noise(const float *spec, int ibin, float global_med)
{
    float s[22];
    int n = 0;
    for (int d = -16; d <= -6; ++d) {
        int b = ibin + d;
        if (b < 2) b = 2;
        if (b > CW_SKIMMER_N_BINS - 3) b = CW_SKIMMER_N_BINS - 3;
        s[n++] = spec[b];
    }
    for (int d = 6; d <= 16; ++d) {
        int b = ibin + d;
        if (b < 2) b = 2;
        if (b > CW_SKIMMER_N_BINS - 3) b = CW_SKIMMER_N_BINS - 3;
        s[n++] = spec[b];
    }
    sort_small_f32(s, n);
    const float local_med = 0.5f * (s[n / 2 - 1] + s[n / 2]);
    const float floor = local_med > global_med ? local_med : global_med;
    return floor < 1e-12f ? 1e-12f : floor;
}

static void detect_peaks(struct cw_skimmer *sk, const float *spec)
{
    const float alpha_spec = (sk->frame_cnt < 33) ? (1.0f / (float)(sk->frame_cnt + 1)) : 0.03f;
    const float one_m_spec = 1.0f - alpha_spec;
    for (int k = 0; k < CW_SKIMMER_N_BINS; ++k) {
        if (spec[k] >= 1e-12f)
            sk->avg_spec[k] = one_m_spec * sk->avg_spec[k] + alpha_spec * spec[k];
        else
            sk->avg_spec[k] = 0.0f;
    }

    const float alpha_pr = (sk->frame_cnt < 5) ? (1.0f / (float)(sk->frame_cnt + 1)) : 0.2f;
    const float one_m_pr = 1.0f - alpha_pr;
    for (int k = 10; k < CW_SKIMMER_N_BINS - 10; ++k) {
        const float side = sk->avg_spec[k - 3] + sk->avg_spec[k + 3];
        if (side > 0.0f) {
            const float inst = (2.0f * sk->avg_spec[k]) / side;
            sk->peak_ratio[k] = one_m_pr * sk->peak_ratio[k] + alpha_pr * inst;
        } else {
            sk->peak_ratio[k] = 0.0f;
        }
    }

    for (int k = 0; k < CW_SKIMMER_N_BINS; ++k) {
        if (sk->birdie_mask[k] && sk->peak_ratio[k] < 1.5f)
            sk->birdie_mask[k] = 0;
        sk->detected[k] = 0;
    }
    if (sk->frame_cnt >= CW_SKIMMER_WARMUP) {
        for (int k = CW_SKIMMER_LO_BIN; k <= CW_SKIMMER_HI_BIN; ++k) {
            if (sk->birdie_mask[k])
                continue;
            const float pr = sk->peak_ratio[k];
            if (pr > 2.5f && pr > sk->peak_ratio[k - 1] && pr > sk->peak_ratio[k + 1])
                sk->detected[k] = 1;
        }
    }
}

static int preferred_bin_for_hz(unsigned hz)
{
    if (!hz)
        return 0;
    int bin = cw_roundf_i((float)hz / CW_BIN_HZ);
    if (bin < CW_SKIMMER_LO_BIN) bin = CW_SKIMMER_LO_BIN;
    if (bin > CW_SKIMMER_HI_BIN) bin = CW_SKIMMER_HI_BIN;
    return bin;
}

static void manage_channels(struct cw_skimmer *sk)
{
    for (int i = 0; i < CW_SKIMMER_MAX_CH; ++i) {
        if (sk->ch[i].used && sk->ch[i].state == 3)
            sk->ch[i].used = 0;
    }

    /* Ensure preferred CW-L / CW-U pitch channel is tracked immediately */
    const int pref_bin = preferred_bin_for_hz(sk->preferred_hz);
    if (pref_bin > 0) {
        int have_pref = 0;
        for (int i = 0; i < CW_SKIMMER_MAX_CH; ++i) {
            if (sk->ch[i].used && sk->ch[i].is_preferred) {
                have_pref = 1;
                break;
            }
        }
        if (!have_pref) {
            int slot = -1;
            for (int i = 0; i < CW_SKIMMER_MAX_CH; ++i) {
                if (!sk->ch[i].used) {
                    slot = i;
                    break;
                }
            }
            if (slot < 0)
                slot = CW_SKIMMER_MAX_CH - 1;
            channel_init(&sk->ch[slot], pref_bin, sk->next_id++, 1);
        }
    }

    for (int i = 0; i < CW_SKIMMER_MAX_CH; ++i) {
        if (!sk->ch[i].used)
            continue;
        int lo = sk->ch[i].matcher.ibin - 2;
        int hi = sk->ch[i].matcher.ibin + 2;
        if (lo < 0) lo = 0;
        if (hi >= CW_SKIMMER_N_BINS) hi = CW_SKIMMER_N_BINS - 1;
        for (int b = lo; b <= hi; ++b)
            sk->detected[b] = 0;
    }

    /* Spawn highest PeakRatio unmasked candidates within the 8-channel cap */
    for (;;) {
        int best_k = -1;
        float best_pr = 0.0f;
        for (int k = CW_SKIMMER_LO_BIN; k <= CW_SKIMMER_HI_BIN; ++k) {
            if (sk->detected[k] && sk->peak_ratio[k] > best_pr) {
                best_pr = sk->peak_ratio[k];
                best_k = k;
            }
        }
        if (best_k < 0)
            break;

        int lo = best_k - 2;
        int hi = best_k + 2;
        if (lo < 0) lo = 0;
        if (hi >= CW_SKIMMER_N_BINS) hi = CW_SKIMMER_N_BINS - 1;
        for (int b = lo; b <= hi; ++b)
            sk->detected[b] = 0;

        int slot = -1;
        for (int i = 0; i < CW_SKIMMER_MAX_CH; ++i) {
            if (!sk->ch[i].used) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            /* Pool full: optionally evict weakest non-decoding, non-preferred, non-primary channel */
            int weak_slot = -1;
            float weak_pr = 1e30f;
            for (int i = 0; i < CW_SKIMMER_MAX_CH; ++i) {
                const struct cw_channel *c = &sk->ch[i];
                if (c->is_preferred || c->id == sk->primary_id || c->state == 1)
                    continue;
                const float pr = sk->peak_ratio[c->matcher.ibin];
                if (pr < weak_pr) {
                    weak_pr = pr;
                    weak_slot = i;
                }
            }
            if (weak_slot >= 0 && best_pr > 1.5f * weak_pr)
                slot = weak_slot;
            else
                break;
        }
        channel_init(&sk->ch[slot], best_k, sk->next_id++, 0);
    }
}

static void merge_collisions(struct cw_skimmer *sk)
{
    for (int i = 0; i < CW_SKIMMER_MAX_CH; ++i) {
        if (!sk->ch[i].used || sk->ch[i].state == 3)
            continue;
        for (int j = i + 1; j < CW_SKIMMER_MAX_CH; ++j) {
            if (!sk->ch[j].used || sk->ch[j].state == 3)
                continue;
            const int diff = sk->ch[i].matcher.ibin - sk->ch[j].matcher.ibin;
            if (diff > -4 && diff < 4) {
                struct cw_channel *a = &sk->ch[i];
                struct cw_channel *b = &sk->ch[j];
                const int sa = (a->is_preferred ? 1000000 : 0) +
                               (a->envelope.active[1] ? 10000 : 0) +
                               (int)a->msg_count * 10 + (a->id == sk->primary_id ? 1 : 0);
                const int sb = (b->is_preferred ? 1000000 : 0) +
                               (b->envelope.active[1] ? 10000 : 0) +
                               (int)b->msg_count * 10 + (b->id == sk->primary_id ? 1 : 0);
                struct cw_channel *win = (sa >= sb) ? a : b;
                struct cw_channel *lose = (sa >= sb) ? b : a;
                lose->state = 3;
                if (sk->peak_ratio[lose->matcher.ibin] > sk->peak_ratio[win->matcher.ibin])
                    win->matcher.ibin = lose->matcher.ibin;
            }
        }
    }
}

static void run_channel(struct cw_skimmer *sk, struct cw_channel *ch,
                        const float *spec, float global_med)
{
    if (ch->history_lag > 0) {
        for (int step = 0; step < 2 && ch->history_lag > 0; ++step) {
            const int32_t h_frame = sk->frame_cnt - (int32_t)ch->history_lag;
            if (h_frame >= 0) {
                const float *hspec = sk->spec_hist[h_frame & 15];
                const float hm = compute_global_median(hspec);
                const float n_in = compute_channel_noise(hspec, ch->matcher.ibin, hm);
                channel_spectrum_arrived(sk, ch, hspec, n_in, h_frame);
            }
            --ch->history_lag;
            if (ch->history_lag == 0 && step == 0) {
                const float n_in = compute_channel_noise(spec, ch->matcher.ibin, global_med);
                channel_spectrum_arrived(sk, ch, spec, n_in, sk->frame_cnt);
            }
        }
    } else {
        const float n_in = compute_channel_noise(spec, ch->matcher.ibin, global_med);
        channel_spectrum_arrived(sk, ch, spec, n_in, sk->frame_cnt);
    }
}

static void seg_append_col(char *row, uint8_t *col, uint32_t *written, char ch)
{
    if (*col == CW_SKIMMER_COLUMNS) {
        for (int k = 1; k < CW_SKIMMER_COLUMNS; ++k)
            row[k - 1] = row[k];
        --(*col);
    }
    row[(*col)++] = ch;
    ++(*written);
}

/* Format primary channel segments & secondary channel summaries for UI. */
static void build_primary_segments(const struct cw_channel *ch, struct cw_display_snapshot *snap)
{
    uint8_t n_seg = 0;
    uint8_t cols[CW_SKIMMER_SEGMENTS] = {0, 0, 0};
    uint32_t written[CW_SKIMMER_SEGMENTS] = {0, 0, 0};
    uint8_t done[CW_SKIMMER_SEGMENTS] = {0, 0, 0};
    uint16_t times[CW_SKIMMER_SEGMENTS] = {
        CW_TIME_UNKNOWN, CW_TIME_UNKNOWN, CW_TIME_UNKNOWN
    };
    char rows[CW_SKIMMER_SEGMENTS][CW_SKIMMER_COLUMNS + 1];

    if (ch->msg_count > 0) {
        n_seg = 1;
        written[0] = ch->msg_drop_cols;
        for (int i = 0; i < (int)ch->msg_count; ++i) {
            const struct cw_char *c = &ch->msg_chars[i];
            const int idx = n_seg - 1;
            seg_append_col(rows[idx], &cols[idx], &written[idx], c->ch);
            if (c->break_kind == 2) {
                done[idx] = 1;
                times[idx] = channel_lookup_end_time(ch, c->timestamp);
                if (i + 1 < (int)ch->msg_count) {
                    if (n_seg < CW_SKIMMER_SEGMENTS) {
                        ++n_seg;
                    } else {
                        for (int s = 0; s < CW_SKIMMER_SEGMENTS - 1; ++s) {
                            cols[s] = cols[s + 1];
                            written[s] = written[s + 1];
                            done[s] = done[s + 1];
                            times[s] = times[s + 1];
                            for (int k = 0; k < cols[s]; ++k)
                                rows[s][k] = rows[s + 1][k];
                        }
                        cols[CW_SKIMMER_SEGMENTS - 1] = 0;
                        written[CW_SKIMMER_SEGMENTS - 1] = 0;
                        done[CW_SKIMMER_SEGMENTS - 1] = 0;
                        times[CW_SKIMMER_SEGMENTS - 1] = CW_TIME_UNKNOWN;
                    }
                }
            } else if (c->break_kind == 1 && i + 1 < (int)ch->msg_count) {
                seg_append_col(rows[idx], &cols[idx], &written[idx], ' ');
            }
        }
    }

    snap->main_count = n_seg;
    snap->main_done = 0;
    for (int s = 0; s < n_seg; ++s) {
        snap->main_len[s] = cols[s];
        snap->main_written[s] = written[s];
        snap->main_time[s] = times[s];
        if (done[s])
            snap->main_done |= (uint8_t)(1u << s);
        for (int k = 0; k < cols[s]; ++k)
            snap->main_text[s][k] = rows[s][k];
        snap->main_text[s][cols[s]] = 0;
    }
}

static void build_other_text(const struct cw_channel *ch, struct cw_display_other *dst)
{
    char full[CW_SKIMMER_MSG_CAP];
    int total = 0;
    for (int i = 0; i < (int)ch->msg_count; ++i) {
        const struct cw_char *c = &ch->msg_chars[i];
        if (total < CW_SKIMMER_MSG_CAP)
            full[total++] = c->ch;
        if (c->break_kind != 0 && i + 1 < (int)ch->msg_count && total < CW_SKIMMER_MSG_CAP)
            full[total++] = ' ';
    }
    if (total == 0) {
        dst->len = 3;
        dst->text[0] = '.';
        dst->text[1] = '.';
        dst->text[2] = '.';
        dst->text[3] = 0;
        return;
    }
    const int off = total > CW_SKIMMER_OTHER_CHARS ? (total - CW_SKIMMER_OTHER_CHARS) : 0;
    const int len = total - off;
    dst->len = (uint8_t)len;
    for (int i = 0; i < len; ++i)
        dst->text[i] = full[off + i];
    dst->text[len] = 0;
}

static int channel_score(const struct cw_skimmer *sk, const struct cw_channel *c, int is_curr_primary)
{
    int sc = 0;
    const int live = (c->envelope.active[1] || (sk->frame_cnt - c->last_char_frame <= 250 && c->msg_count > 0));
    if (!live && c->msg_count == 0)
        return -100000;
    if (c->msg_count > 0)
        sc += 100000;
    if (c->envelope.active[1])
        sc += 50000;
    if (c->is_preferred && c->envelope.active[1])
        sc += 4000; /* Slight preference when tuned pitch is active */
    const int snr = channel_snr(c);
    sc += snr * 100;
    if (is_curr_primary && live)
        sc += 300;  /* +3 dB stickiness prevents UI flip-flop */
    const int pr = (int)(sk->peak_ratio[c->matcher.ibin] * 10.0f);
    sc += pr < 500 ? pr : 500;
    return sc;
}

static void build_snapshot(struct cw_skimmer *sk, struct cw_display_snapshot *snap)
{
    snap->level = sk->level;
    snap->main_count = 0;
    snap->main_done = 0;
    snap->active_count = 0;
    snap->other_count = 0;
    snap->primary_hz = (uint16_t)sk->preferred_hz;
    snap->primary_wpm = 0;

    int active_idx[CW_SKIMMER_MAX_CH];
    int active_sc[CW_SKIMMER_MAX_CH];
    int n_act = 0;

    int have_decoded = 0;
    for (int i = 0; i < CW_SKIMMER_MAX_CH; ++i) {
        const struct cw_channel *c = &sk->ch[i];
        if (!c->used || c->state == 3)
            continue;
        if (c->msg_count > 0)
            have_decoded = 1;
        if (c->envelope.active[1] || c->state == 1 || c->msg_count > 0) {
            active_idx[n_act] = i;
            active_sc[n_act] = channel_score(sk, c, c->id == sk->primary_id);
            ++n_act;
        }
    }
    if (!n_act) {
        sk->primary_id = 0;
        return;
    }

    /* Sort candidates descending by score */
    for (int i = 0; i < n_act; ++i) {
        for (int j = i + 1; j < n_act; ++j) {
            if (active_sc[j] > active_sc[i]) {
                const int ts = active_sc[i]; active_sc[i] = active_sc[j]; active_sc[j] = ts;
                const int ti = active_idx[i]; active_idx[i] = active_idx[j]; active_idx[j] = ti;
            }
        }
    }

    const struct cw_channel *pri = &sk->ch[active_idx[0]];
    sk->primary_id = pri->id;
    snap->primary_hz = (uint16_t)cw_roundf_i((float)pri->matcher.ibin * CW_BIN_HZ);
    snap->primary_wpm = !pri->extractor.stats.first_batch
        ? (uint16_t)cw_roundf_i(stats_wpm(&pri->extractor.stats))
        : 0u;
    build_primary_segments(pri, snap);

    int others = 0;
    for (int i = 1; i < n_act && others < CW_SKIMMER_MAX_CH - 1; ++i) {
        const struct cw_channel *c = &sk->ch[active_idx[i]];
        /* Only surface secondary stations that have calibrated & decoded text. */
        if (c->msg_count == 0)
            continue;
        struct cw_display_other *dst = &snap->others[others++];
        dst->hz = (uint16_t)cw_roundf_i((float)c->matcher.ibin * CW_BIN_HZ);
        const float wpm = !c->extractor.stats.first_batch ? stats_wpm(&c->extractor.stats) : 0.0f;
        dst->wpm = (uint8_t)(wpm > 99.0f ? 99 : cw_roundf_i(wpm));
        build_other_text(c, dst);
    }
    snap->other_count = (uint8_t)others;
    snap->active_count = have_decoded ? (uint8_t)(others + 1) : (uint8_t)n_act;
}

static void process_frame_12k(struct cw_skimmer *sk, const int32_t peak)
{
    if (peak > (int32_t)sk->level)
        sk->level = (uint16_t)(peak < 65535 ? peak : 65535);
    else
        sk->level = (uint16_t)((sk->level * 7u + (unsigned)(peak < 65535 ? peak : 65535)) >> 3);

    ++sk->raw_frames;
    if (sk->raw_frames < CW_SKIMMER_OVERLAP)
        return;

    float *spec = sk->spec_hist[sk->frame_cnt & 15];
    rfft1024_power(sk, spec);

    detect_peaks(sk, spec);
    manage_channels(sk);

    const float global_med = compute_global_median(spec);
    for (int i = 0; i < CW_SKIMMER_MAX_CH; ++i) {
        if (sk->ch[i].used && sk->ch[i].state != 3)
            run_channel(sk, &sk->ch[i], spec, global_med);
    }

    ++sk->frame_cnt;
    if ((sk->frame_cnt & 31) == 0)
        merge_collisions(sk);
}

void cw_skimmer_init_vfp(struct cw_skimmer *sk)
{
    cw_zero(sk, sizeof(*sk));
    sk->next_id = 1;

    /* 4-term Blackman-Harris * 25 Hz unnormalized Sinc window / sqrt(2*pi*N) */
    const float norm = 1.0f / cw_sqrtf(CW_TWO_PI * (float)CW_SKIMMER_FFT_N);
    const float fc = 25.0f / (float)CW_SKIMMER_FS;
    const float omega = CW_TWO_PI * fc;
    for (int i = 0; i <= CW_SKIMMER_FFT_N / 2; ++i) {
        const float t = (float)i / (float)CW_SKIMMER_FFT_N;
        const float bh = 0.35875f
                       - 0.48829f * cw_cosf(CW_TWO_PI * t)
                       + 0.14128f * cw_cosf(4.0f * CW_PI * t)
                       - 0.01168f * cw_cosf(6.0f * CW_PI * t);
        const float k = (float)(i - CW_SKIMMER_FFT_N / 2);
        const float sinc_u = (k == 0.0f) ? omega : (cw_sinf(omega * k) / k);
        sk->win_half[i] = (bh * sinc_u) * norm;
    }
}

void cw_skimmer_discontinuity_vfp(struct cw_skimmer *sk)
{
    cw_zero(sk->ring, sizeof(sk->ring));
    cw_zero(sk->resamp_hist, sizeof(sk->resamp_hist));
    cw_zero(sk->spec_hist, sizeof(sk->spec_hist));
    cw_zero(sk->avg_spec, sizeof(sk->avg_spec));
    cw_zero(sk->peak_ratio, sizeof(sk->peak_ratio));
    cw_zero(sk->birdie_mask, sizeof(sk->birdie_mask));
    cw_zero(sk->ch, sizeof(sk->ch));
    sk->ring_pos = 0;
    sk->hop_fill = 0;
    sk->resamp_phase = 0;
    sk->raw_frames = 0;
    sk->frame_cnt = 0;
    sk->primary_id = 0;
    sk->need_time = 0;
    sk->level = 0;
}

void cw_skimmer_set_preferred_vfp(struct cw_skimmer *sk, unsigned preferred_hz)
{
    if (sk->preferred_hz == preferred_hz)
        return;
    sk->preferred_hz = preferred_hz;
    const int pref_bin = preferred_bin_for_hz(preferred_hz);
    int matched = 0;
    for (int i = 0; i < CW_SKIMMER_MAX_CH; ++i) {
        if (!sk->ch[i].used)
            continue;
        if (pref_bin > 0 && cw_roundf_i((float)sk->ch[i].matcher.ibin) >= pref_bin - 2 &&
            sk->ch[i].matcher.ibin <= pref_bin + 2) {
            sk->ch[i].is_preferred = 1;
            matched = 1;
        } else {
            sk->ch[i].is_preferred = 0;
        }
    }
    if (pref_bin > 0 && !matched) {
        for (int i = 0; i < CW_SKIMMER_MAX_CH; ++i) {
            if (!sk->ch[i].used) {
                channel_init(&sk->ch[i], pref_bin, sk->next_id++, 1);
                break;
            }
        }
    }
}

void cw_skimmer_feed_vfp(struct cw_skimmer *sk, const int16_t *pcm, unsigned count,
                         struct cw_display_snapshot *out_snap)
{
    float rh[CW_RESAMP_TAPS];
    for (int r = 0; r < CW_RESAMP_TAPS; ++r)
        rh[r] = sk->resamp_hist[r];

    int32_t peak = 0;
    for (unsigned n = 0; n < count; ++n) {
        const int32_t s = pcm[n];
        const int32_t as = s < 0 ? -s : s;
        if (as > peak)
            peak = as;

        for (int r = CW_RESAMP_TAPS - 1; r > 0; --r)
            rh[r] = rh[r - 1];
        rh[0] = (float)s * (1.0f / 64.0f);

        const uint32_t ph = sk->resamp_phase;
        sk->resamp_phase = (ph + 1u) & 3u;
        if (ph < CW_RESAMP_PHASES) {
            const float *c = cw_resamp_coeff[ph];
            float y = 0.0f;
            for (int r = 0; r < CW_RESAMP_TAPS; ++r)
                y += c[r] * rh[r];
            sk->ring[sk->ring_pos] = y;
            sk->ring_pos = (sk->ring_pos + 1u) & (CW_SKIMMER_FFT_N - 1u);
            if (++sk->hop_fill == CW_SKIMMER_HOP) {
                sk->hop_fill = 0;
                process_frame_12k(sk, peak);
            }
        }
    }
    for (int r = 0; r < CW_RESAMP_TAPS; ++r)
        sk->resamp_hist[r] = rh[r];
    if (out_snap)
        build_snapshot(sk, out_snap);
}
