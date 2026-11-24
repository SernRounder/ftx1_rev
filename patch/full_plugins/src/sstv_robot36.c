#include "sstv_robot36.h"

/*
 * Pure freestanding C11 Robot 36 streaming RX/TX codec.
 * - Zero dynamic allocation, zero stdio/stdlib/string/math, zero float/double,
 *   zero mutable globals/statics, zero 64-bit variable division.
 */

enum {
    TX_STAGE_LEADER1 = 0,
    TX_STAGE_BREAK,
    TX_STAGE_LEADER2,
    TX_STAGE_VIS,
    TX_STAGE_LINE_SYNC,
    TX_STAGE_LINE_PORCH,
    TX_STAGE_LINE_Y,
    TX_STAGE_LINE_SEP,
    TX_STAGE_LINE_CPORCH,
    TX_STAGE_LINE_CHROMA,
    TX_STAGE_DONE
};

enum {
    R36_LEADER_SAMPLES   = 4800u,
    R36_BREAK_SAMPLES    = 160u,
    R36_VIS_BIT_SAMPLES  = 480u,
    R36_SYNC_SAMPLES     = 144u,
    R36_PORCH_SAMPLES    = 48u,
    R36_Y_SAMPLES        = 1408u,
    R36_SEP_SAMPLES      = 72u,
    R36_CPORCH_SAMPLES   = 24u,
    R36_CHROMA_SAMPLES   = 704u,
    R36_LINE_SAMPLES     = 2400u,
    R36_LINE_PERIOD_NOM  = (2400 << 12),
    R36_LINE_PERIOD_MIN  = (2400 << 12) - 49152, /* -5000 ppm */
    R36_LINE_PERIOD_MAX  = (2400 << 12) + 49152, /* +5000 ppm */
    R36_FIR_HALF         = SSTV_R36_FIR_RING / 2 - 1,
    R36_FIR_MASK         = SSTV_R36_FIR_RING - 1,
    R36_MIN_AFC_Q2       = -800 * 4, /* Keeps the 1100 Hz VIS bit at or above 300 Hz. */
    R36_MAX_AFC_Q2       =  700 * 4, /* Keeps peak pixel tones at or below 3000 Hz. */
    R36_LEADER_Q2        = 1900 * 4,
    R36_LEADER_TOL_Q2    = 80 * 4,
    R36_LEADER_MIN       = 1200,
    R36_LEADER_EDGE_HOLD = 64u, /* Keep the estimate through a filtered tone transition. */
    R36_IQ_SHIFT         = 7u,     /* Q15 FIR coefficients leave eight fractional bits. */
    R36_PWR_MAX          = 1024u,  /* The envelope is used only for tone presence. */
    R36_ENV_SHIFT        = 5u,
    R36_MIN_PWR_GATE     = 12u << R36_ENV_SHIFT,
    R36_LATE_LAG         = 64u,
    R36_LATE_LINE_TOL    = 48u,
    R36_MAX_RECOVER_GAP  = 32000u,               /* 2.0 s at 16 kHz */
    M2_SYNC_SAMPLES      = 78u,
    /* Martin M2 at 16 kHz, Q12 samples: 0.572, 73.216 and 226.798 ms. */
    M2_PORCH_Q12         = 37487,
    M2_SCAN_Q12          = 4798284,
    M2_LINE_Q12          = 14863434,
    M2_LINE_TOL          = M2_LINE_Q12 / 200,
    M2_SOURCE_PIXELS     = 160
};

/* 63-tap analytic FIR, 180–3350 Hz at 16 kHz, Kaiser beta 4.5, Q15.
 * I is even and Q is odd. The wider passband includes shifted VIS and pixels.
 */
static const int16_t R36_H_I_HALF[R36_FIR_HALF + 1] = {
    6492, 4668, 899, -1589, -1427, -55, 474, -175,
    -814, -615, -40, 89, -265, -497, -306, -21,
    -18, -210, -274, -135, -7, -35, -123, -123,
    -45, 1, -22, -52, -39, -8, 2, -7,
};

static const int16_t R36_H_Q_HALF[R36_FIR_HALF] = {
    3877, 4817, 2851, 552, -19, 767, 1249, 740,
    28, -30, 382, 530, 218, -88, -31, 188,
    209, 25, -93, -24, 79, 61, -29, -60,
    -13, 25, 7, -24, -24, -4, 4,
};

/* atan(k / 64) * 65536 / (2 * pi), k = 0..64 */
static const uint16_t R36_ATAN_LUT[65] = {
    0u, 163u, 326u, 489u, 651u, 813u, 975u, 1136u,
    1297u, 1457u, 1617u, 1775u, 1933u, 2090u, 2246u, 2401u,
    2555u, 2708u, 2860u, 3010u, 3159u, 3307u, 3453u, 3599u,
    3742u, 3884u, 4025u, 4164u, 4302u, 4438u, 4572u, 4705u,
    4836u, 4966u, 5094u, 5220u, 5344u, 5467u, 5589u, 5708u,
    5826u, 5943u, 6058u, 6171u, 6282u, 6392u, 6500u, 6607u,
    6712u, 6815u, 6917u, 7018u, 7117u, 7214u, 7310u, 7405u,
    7498u, 7589u, 7679u, 7768u, 7856u, 7942u, 8026u, 8110u,
    8192u
};

/* Quarter-wave sine LUT: round(sin(k * pi / 512) * 28672), k = 0..256 */
static const int16_t R36_SIN_Q15[257] = {
        0,   176,   352,   528,   704,   880,  1055,  1231,  1407,  1583,  1758,  1934,  2109,  2285,  2460,  2635,
     2810,  2985,  3160,  3335,  3510,  3684,  3859,  4033,  4207,  4381,  4555,  4728,  4902,  5075,  5248,  5421,
     5594,  5766,  5938,  6110,  6282,  6454,  6625,  6796,  6967,  7137,  7308,  7477,  7647,  7817,  7986,  8155,
     8323,  8491,  8659,  8827,  8994,  9161,  9327,  9493,  9659,  9825,  9990, 10155, 10319, 10483, 10646, 10810,
    10972, 11135, 11297, 11458, 11619, 11780, 11940, 12100, 12259, 12418, 12576, 12734, 12891, 13048, 13205, 13360,
    13516, 13671, 13825, 13979, 14132, 14285, 14437, 14589, 14740, 14891, 15041, 15191, 15339, 15488, 15636, 15783,
    15929, 16075, 16221, 16365, 16510, 16653, 16796, 16938, 17080, 17221, 17361, 17501, 17640, 17778, 17916, 18053,
    18189, 18325, 18460, 18594, 18728, 18861, 18993, 19124, 19255, 19385, 19514, 19643, 19771, 19898, 20024, 20149,
    20274, 20398, 20521, 20644, 20766, 20887, 21007, 21126, 21245, 21362, 21479, 21595, 21711, 21825, 21939, 22052,
    22164, 22275, 22385, 22495, 22603, 22711, 22818, 22924, 23030, 23134, 23237, 23340, 23442, 23543, 23643, 23742,
    23840, 23937, 24034, 24129, 24224, 24317, 24410, 24502, 24593, 24683, 24772, 24860, 24947, 25033, 25119, 25203,
    25286, 25369, 25450, 25531, 25611, 25689, 25767, 25843, 25919, 25994, 26068, 26140, 26212, 26283, 26353, 26422,
    26489, 26556, 26622, 26687, 26751, 26814, 26875, 26936, 26996, 27055, 27112, 27169, 27225, 27280, 27333, 27386,
    27437, 27488, 27537, 27586, 27633, 27680, 27725, 27769, 27813, 27855, 27896, 27936, 27975, 28013, 28050, 28086,
    28121, 28155, 28188, 28219, 28250, 28279, 28308, 28335, 28362, 28387, 28411, 28434, 28456, 28477, 28497, 28516,
    28534, 28551, 28566, 28581, 28594, 28607, 28618, 28628, 28637, 28646, 28653, 28659, 28663, 28667, 28670, 28671,
    28672
};

static int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static uint8_t clamp_u8(int32_t v)
{
    if (v <= 0) return 0u;
    if (v >= 255) return 255u;
    return (uint8_t)v;
}

static int32_t abs_i32(int32_t v)
{
    return (v < 0) ? -v : v;
}

static void zero_bytes(void *dst, size_t n)
{
    volatile uint8_t *p = (volatile uint8_t *)dst;
    size_t i;
    for (i = 0u; i < n; ++i) {
        p[i] = 0u;
    }
}

static void fill_u8(uint8_t *dst, uint8_t val, size_t n)
{
    size_t i;
    for (i = 0u; i < n; ++i) {
        dst[i] = val;
    }
}

static uint16_t atan2_u16(int64_t y, int64_t x)
{
    uint64_t ax = (x < 0) ? (uint64_t)(-x) : (uint64_t)x;
    uint64_t ay = (y < 0) ? (uint64_t)(-y) : (uint64_t)y;
    uint64_t num, den;
    uint32_t ratio, idx, frac, a;

    if (ax == 0u && ay == 0u) {
        return 0u;
    }
    if (ax >= ay) {
        num = ay;
        den = ax;
    } else {
        num = ax;
        den = ay;
    }
    while (den >= 65536u) {
        den >>= 1u;
        num >>= 1u;
    }
    if (den == 0u) {
        ratio = 32768u;
    } else {
        uint32_t num32 = (uint32_t)num;
        uint32_t den32 = (uint32_t)den;
        ratio = (num32 << 15u) / den32;
    }
    if (ratio >= 32768u) {
        a = 8192u;
    } else {
        idx = ratio >> 9u;
        frac = ratio & 511u;
        a = (uint32_t)R36_ATAN_LUT[idx] +
            ((((uint32_t)R36_ATAN_LUT[idx + 1u] - (uint32_t)R36_ATAN_LUT[idx]) * frac) >> 9u);
    }

    if (ax < ay) {
        a = 16384u - a;
    }
    if (x < 0) {
        a = 32768u - a;
    }
    if (y < 0) {
        a = (65536u - a) & 65535u;
    }
    return (uint16_t)a;
}

static int32_t rx_freq_comp_at(const sstv_r36_rx_t *ctx, uint64_t seq)
{
    return ctx->freq_ring[(uint32_t)seq & (SSTV_R36_HIST_LEN - 1u)] - (int32_t)ctx->df_q2;
}

static int32_t rx_mean_comp_q2(const sstv_r36_rx_t *ctx, uint64_t seq_lo, uint64_t seq_hi)
{
    uint64_t s;
    int32_t sum = 0;
    uint32_t cnt = 0u;
    if (seq_hi <= seq_lo) {
        return 0;
    }
    for (s = seq_lo; s < seq_hi; ++s) {
        sum += rx_freq_comp_at(ctx, s);
        cnt++;
    }
    return sum / (int32_t)cnt;
}

/* BT.601 fixed-point YCbCr -> RGB888 (Q14) */
static void ycbcr_line_to_rgb888(const uint8_t *y_buf,
                                 const uint8_t *cb_buf,
                                 const uint8_t *cr_buf,
                                 uint8_t *rgb_out)
{
    size_t x;
    for (x = 0u; x < SSTV_R36_WIDTH; ++x) {
        int32_t y  = ((int32_t)y_buf[x]) << 14;
        int32_t cb = (int32_t)cb_buf[x] - 128;
        int32_t cr = (int32_t)cr_buf[x] - 128;
        int32_t r  = (y + 22970 * cr + 8192) >> 14;
        int32_t g  = (y - 5638 * cb - 11700 * cr + 8192) >> 14;
        int32_t b  = (y + 29032 * cb + 8192) >> 14;
        rgb_out[x * 3u + 0u] = clamp_u8(r);
        rgb_out[x * 3u + 1u] = clamp_u8(g);
        rgb_out[x * 3u + 2u] = clamp_u8(b);
    }
}

static void rx_reset_fir(sstv_r36_rx_t *ctx)
{
    zero_bytes(ctx->fir_hist, sizeof(ctx->fir_hist));
    ctx->fir_valid = 0u;
    ctx->fir_pos = 0u;
    ctx->prev_i = 0;
    ctx->prev_q = 0;
    ctx->env_lpf = 0u;
    ctx->sum16 = 0u;
    ctx->sum64 = 0u;
    zero_bytes(ctx->freq_ring, sizeof(ctx->freq_ring));
}

static void rx_reset_hunt(sstv_r36_rx_t *ctx)
{
    ctx->state = RX_STATE_HUNT_LEADER;
    ctx->missed_syncs = 0u;
    ctx->need_resync_flag = 0u;
    ctx->align_sep_parity = 0u;
    ctx->have_even = 0u;
    ctx->have_last_cb = 0u;
    ctx->have_last_cr = 0u;
    ctx->leader_drop_cnt = 0u;
    ctx->df_q2 = 0;
    ctx->tone_run = 0u;
    ctx->tone_sum = 0;
    ctx->state_start_seq = 0u;
    ctx->vis_t0_seq = 0u;
    ctx->resync_min_seq = 0u;
    ctx->hunt_sync_seq = 0u;
    ctx->hunt_matches = 0u;
    ctx->late_lock = 0u;
    ctx->mode = SSTV_R36_VIS_CODE;
    ctx->anchor_seq = 0u;
    ctx->anchor_frac_q12 = 0;
    ctx->line_period_q12 = R36_LINE_PERIOD_NOM;
    ctx->line_idx = 0u;
    ctx->lines_emitted = 0u;
}

static void rx_emit_partial(sstv_r36_rx_t *ctx)
{
    if (!ctx->on_line) {
        return;
    }
    if (ctx->have_even) {
        const uint8_t *cb = ctx->have_last_cb ? ctx->last_cb : NULL;
        if (!cb) {
            fill_u8(ctx->odd_cb, 128u, SSTV_R36_WIDTH);
            cb = ctx->odd_cb;
        }
        ycbcr_line_to_rgb888(ctx->even_y, cb, ctx->even_cr, ctx->rgb_out);
        ctx->lines_emitted++;
        ctx->on_line(ctx->line_idx - 1u, ctx->rgb_out,
                     SSTV_R36_FLAG_SYNC_OK | SSTV_R36_FLAG_FRAME_PARTIAL,
                     ctx->user);
        ctx->have_even = 0u;
    } else if (ctx->lines_emitted > 0u) {
        ctx->on_line(ctx->line_idx, NULL, SSTV_R36_FLAG_FRAME_PARTIAL, ctx->user);
    }
}

/*
 * Search [nom - half_win .. nom + half_win] for the 1200 Hz -> 1500 Hz sync end edge.
 * All candidate indices must already be in [ring_head_seq - HIST_LEN + 64 .. ring_head_seq - 48].
 */
static int rx_find_sync_edge(const sstv_r36_rx_t *ctx,
                             uint64_t nom_seq,
                             int32_t half_win,
                             uint64_t *out_seq,
                             int32_t *out_frac_q12)
{
    int32_t d;
    int32_t best_d = 0;
    int32_t best_err = 0x7FFFFFFF;
    int32_t err_m1 = 0, err_p1 = 0;
    int64_t min_avail = (ctx->ring_head_seq > (uint64_t)(SSTV_R36_HIST_LEN - 64u))
                        ? (int64_t)(ctx->ring_head_seq - (uint64_t)(SSTV_R36_HIST_LEN - 64u))
                        : 64;
    int64_t max_avail = (int64_t)ctx->ring_head_seq - 48;

    for (d = -half_win; d <= half_win; ++d) {
        int64_t cand = (int64_t)nom_seq + d;
        int32_t err = 0;
        int32_t k;
        if (cand < min_avail || cand > max_avail) {
            continue;
        }
        for (k = -44; k <= -4; k += 2) {
            int32_t f = rx_freq_comp_at(ctx, (uint64_t)(cand + k));
            err += abs_i32(f - 4800); /* 1200 Hz in Q2 */
        }
        for (k = 4; k <= 40; k += 2) {
            int32_t f = rx_freq_comp_at(ctx, (uint64_t)(cand + k));
            err += abs_i32(f - 6000); /* 1500 Hz in Q2 */
        }
        if (err < best_err) {
            best_err = err;
            best_d = d;
        }
    }

    if (best_err == 0x7FFFFFFF) {
        return 0;
    }

    {
        uint64_t best_s = (uint64_t)((int64_t)nom_seq + best_d);
        int32_t sync_mean = rx_mean_comp_q2(ctx, best_s - 48u, best_s - 4u);
        int32_t porch_mean = rx_mean_comp_q2(ctx, best_s + 4u, best_s + 40u);
        int32_t k;
        int32_t delta_q12 = 0;

        /* Verify genuine 1200 Hz sync -> >=1500 Hz porch step */
        if (sync_mean < 4160 || sync_mean > 5440) { /* [1040..1360 Hz] */
            return 0;
        }
        if (porch_mean < 5440 || (porch_mean - sync_mean) < 720) { /* step >= 180 Hz */
            return 0;
        }

        /* Fine parabolic refinement using +/-1 errors */
        for (k = -44; k <= -4; k += 2) {
            err_m1 += abs_i32(rx_freq_comp_at(ctx, best_s - 1u + (uint64_t)k) - 4800);
            err_p1 += abs_i32(rx_freq_comp_at(ctx, best_s + 1u + (uint64_t)k) - 4800);
        }
        for (k = 4; k <= 40; k += 2) {
            err_m1 += abs_i32(rx_freq_comp_at(ctx, best_s - 1u + (uint64_t)k) - 6000);
            err_p1 += abs_i32(rx_freq_comp_at(ctx, best_s + 1u + (uint64_t)k) - 6000);
        }
        {
            int32_t denom = 2 * (err_m1 - 2 * best_err + err_p1);
            if (denom > 0) {
                delta_q12 = ((err_m1 - err_p1) << 12) / denom;
                delta_q12 = clamp_i32(delta_q12, -2048, 2048);
            }
        }
        if (delta_q12 < 0) {
            *out_seq = best_s - 1u;
            *out_frac_q12 = 4096 + delta_q12;
        } else {
            *out_seq = best_s;
            *out_frac_q12 = delta_q12;
        }
    }
    return 1;
}

/* Martin's porch is only nine samples, so evaluate the sync against the
   start of the first color scan, where even black is above 1200 Hz. */
static int rx_find_m2_sync(const sstv_r36_rx_t *ctx, uint64_t expected, int half_window,
                           uint64_t *edge)
{
    int32_t best = INT32_MAX;
    for (int i = -half_window; i <= half_window; ++i) {
        const int64_t at = (int64_t)expected + i;
        if (at < 64 || (uint64_t)at + 23u >= ctx->ring_head_seq ||
            (uint64_t)at + SSTV_R36_HIST_LEN - 64u < ctx->ring_head_seq)
            continue;
        const uint64_t seq = (uint64_t)at;
        const int32_t sync = rx_mean_comp_q2(ctx, seq - 53u, seq - 16u);
        const int32_t scan = rx_mean_comp_q2(ctx, seq + 5u, seq + 22u);
        if (abs_i32(sync - 4800) > 640 || scan - sync < 640)
            continue;
        int32_t score = 2 * abs_i32(i);
        for (int j = -18; j < 0; j += 2)
            score += abs_i32(rx_freq_comp_at(ctx, (uint64_t)(at + j)) - 4800);
        for (unsigned j = 1; j < 17u; j += 2) {
            const int32_t f = rx_freq_comp_at(ctx, seq + j);
            if (f < 6000)
                score += 6000 - f;
        }
        if (score < best) {
            best = score;
            *edge = seq;
        }
    }
    return best != INT32_MAX;
}

static void rx_start_frame(sstv_r36_rx_t *ctx, uint64_t seq, int32_t frac, uint8_t mode, uint8_t late)
{
    ctx->state = RX_STATE_DECODE;
    ctx->anchor_seq = seq;
    ctx->anchor_frac_q12 = frac;
    ctx->mode = mode;
    ctx->line_period_q12 = mode == SSTV_M2_VIS_CODE ? M2_LINE_Q12 : R36_LINE_PERIOD_NOM;
    ctx->late_lock = late;
    if (ctx->on_line) {
        const uint32_t flags = SSTV_R36_FLAG_FRAME_START | (late ? SSTV_R36_FLAG_LATE_LOCK : 0u);
        ctx->on_line(0u, NULL, flags, ctx->user);
    }
}

/* Two correctly spaced intervals must also carry alternating separators.
   Start after an odd separator so the first captured row can be paired
   by the regular even/odd color decoder. */
static void rx_hunt_scanline(sstv_r36_rx_t *ctx, uint64_t now)
{
    if ((now & 7u) || now < 256u || ctx->env_lpf < R36_MIN_PWR_GATE)
        return;
    uint64_t edge = now - R36_LATE_LAG;
    const uint64_t last = ctx->hunt_sync_seq;
    if (last && edge < last + R36_LINE_SAMPLES - R36_LATE_LINE_TOL)
        return;

    const int32_t near = rx_mean_comp_q2(ctx, edge - 62u, edge - 18u);
    if (near < 4800 + R36_MIN_AFC_Q2 - 160 || near > 4800 + R36_MAX_AFC_Q2 + 160)
        return;
    const int32_t middle = rx_mean_comp_q2(ctx, edge - 120u, edge - 82u);
    const int32_t porch = rx_mean_comp_q2(ctx, edge + 12u, edge + 38u);
    if (abs_i32(near - middle) > 260 || abs_i32(porch - middle - 1200) > 360)
        return;
    const int32_t before = rx_mean_comp_q2(ctx, edge - 188u, edge - 158u);
    if (before < middle + 680)
        return;

    ctx->df_q2 = (int16_t)clamp_i32(middle - 4800, R36_MIN_AFC_Q2, R36_MAX_AFC_Q2);
    int32_t frac = 0;
    if (!rx_find_sync_edge(ctx, edge, 12, &edge, &frac)) {
        ctx->df_q2 = 0;
        return;
    }
    if (last && edge - last + R36_LATE_LINE_TOL >= R36_LINE_SAMPLES &&
        edge - last <= R36_LINE_SAMPLES + R36_LATE_LINE_TOL &&
        abs_i32(middle - ctx->hunt_sync_q2) <= 320) {
        const uint64_t sep_start = last + R36_PORCH_SAMPLES + R36_Y_SAMPLES + 16u;
        const int32_t sep = rx_mean_comp_q2(ctx, sep_start, sep_start + 40u);
        const unsigned odd = sep > 7600;
        if (abs_i32(sep - (odd ? 9200 : 6000)) <= 520) {
            ctx->hunt_matches = ctx->hunt_matches && ctx->hunt_parity != odd
                                ? ctx->hunt_matches + 1u : 1u;
            ctx->hunt_parity = odd;
            if (odd && ctx->hunt_matches >= 2u) {
                rx_start_frame(ctx, edge, frac, SSTV_R36_VIS_CODE, 1u);
                return;
            }
        } else {
            ctx->hunt_matches = 0u;
        }
    } else {
        ctx->hunt_matches = 0u;
    }
    ctx->hunt_sync_seq = edge;
    ctx->hunt_sync_q2 = (int16_t)middle;
    ctx->df_q2 = 0;
}

static uint8_t rx_sample_pixel_u8(const sstv_r36_rx_t *ctx,
                                  uint64_t base_seq,
                                  int32_t t0_q12,
                                  int32_t t1_q12)
{
    int32_t s0 = t0_q12 >> 12;
    int32_t f0 = t0_q12 & 4095;
    int32_t s1 = t1_q12 >> 12;
    int32_t f1 = t1_q12 & 4095;
    int64_t max_seq = (int64_t)ctx->ring_head_seq - 1;
    int32_t wsum = 0;
    int32_t fsum = 0;
    const int martin = ctx->mode == SSTV_M2_VIS_CODE;
    int32_t s;

    if (s1 <= s0) {
        int64_t idx = (int64_t)base_seq + s0;
        if (idx > max_seq) idx = max_seq;
        if (idx < 0) idx = 0;
        {
            int32_t fc = clamp_i32(rx_freq_comp_at(ctx, (uint64_t)idx), 6000, 9200);
            return (uint8_t)(((fc - 6000) * 255 + 1600) / 3200);
        }
    }

    for (s = s0; s <= s1; ++s) {
        int32_t w;
        int64_t idx;
        int32_t fc;
        if (s == s0) {
            w = 4096 - f0;
        } else if (s == s1) {
            w = f1;
        } else {
            w = 4096;
        }
        if (w == 0u) {
            continue;
        }
        idx = (int64_t)base_seq + s;
        if (idx > max_seq) idx = max_seq;
        if (idx < 0) idx = 0;
        fc = rx_freq_comp_at(ctx, (uint64_t)idx);
        /* Martin averages a full 160-column pixel. Clip the mean to avoid
           a false brightness shift from alternating phase excursions. */
        if (!martin)
            fc = clamp_i32(fc, 6000, 9200);
        fsum += fc * w;
        wsum += w;
    }

    if (wsum == 0u) {
        return 0u;
    }
    {
        int32_t avg_q2 = (fsum + wsum / 2) / wsum;
        avg_q2 = clamp_i32(avg_q2, 6000, 9200);
        return (uint8_t)(((avg_q2 - 6000) * 255 + 1600) / 3200);
    }
}

static void rx_decode_scanline(sstv_r36_rx_t *ctx,
                               uint64_t next_anchor_seq,
                               int32_t next_frac_q12,
                               uint8_t sync_ok)
{
    int32_t line_len_q12;
    int32_t q, rem;
    int32_t y_start_q12, y_span_q12;
    int32_t sep_lo_q12, sep_hi_q12;
    int32_t c_start_q12, c_span_q12;
    uint32_t x;
    uint8_t *y_dst;
    uint8_t *c_dst;
    uint8_t is_odd;
    uint32_t base_flags = (sync_ok ? SSTV_R36_FLAG_SYNC_OK : 0u);

    line_len_q12 = ((int32_t)(next_anchor_seq - ctx->anchor_seq) << 12) +
                   (next_frac_q12 - ctx->anchor_frac_q12);
    if (line_len_q12 < (2100 << 12) || line_len_q12 > (2700 << 12)) {
        line_len_q12 = ctx->line_period_q12;
    }

    q = line_len_q12 / 2400;
    rem = line_len_q12 % 2400;

    y_start_q12 = ctx->anchor_frac_q12 + q * 48 + (rem * 48) / 2400;
    y_span_q12  = q * 1408 + (rem * 1408) / 2400;
    sep_lo_q12  = ctx->anchor_frac_q12 + q * 1472 + (rem * 1472) / 2400;
    sep_hi_q12  = ctx->anchor_frac_q12 + q * 1512 + (rem * 1512) / 2400;
    c_start_q12 = ctx->anchor_frac_q12 + q * 1552 + (rem * 1552) / 2400;
    c_span_q12  = q * 704 + (rem * 704) / 2400;

    /* Check separator frequency (1500 Hz even, 2300 Hz odd) */
    {
        uint64_t s0 = ctx->anchor_seq + (uint64_t)(sep_lo_q12 >> 12);
        uint64_t s1 = ctx->anchor_seq + (uint64_t)(sep_hi_q12 >> 12);
        int32_t sep_f = rx_mean_comp_q2(ctx, s0, s1);
        uint8_t sep_odd = (sep_f >= 7600) ? 1u : 0u; /* > 1900 Hz */

        /* If resyncing after a gap/dropout, align line_idx parity to observed separator tone */
        if (ctx->align_sep_parity && sep_odd != (uint8_t)(ctx->line_idx & 1u)) {
            if (ctx->line_idx < (SSTV_R36_HEIGHT - 1u)) {
                ctx->line_idx++;
            } else if (ctx->line_idx > 0u) {
                ctx->line_idx--;
            }
        }
        ctx->align_sep_parity = 0u;
        is_odd = (uint8_t)(ctx->line_idx & 1u);
    }

    y_dst = is_odd ? ctx->odd_y : ctx->even_y;
    c_dst = is_odd ? ctx->odd_cb : ctx->even_cr;

    for (x = 0u; x < SSTV_R36_WIDTH; ++x) {
        int32_t yt0 = y_start_q12 + (int32_t)(((uint32_t)x * (uint32_t)y_span_q12) / SSTV_R36_WIDTH);
        int32_t yt1 = y_start_q12 + (int32_t)(((uint32_t)(x + 1u) * (uint32_t)y_span_q12) / SSTV_R36_WIDTH);
        int32_t ct0 = c_start_q12 + (int32_t)(((uint32_t)x * (uint32_t)c_span_q12) / SSTV_R36_WIDTH);
        int32_t ct1 = c_start_q12 + (int32_t)(((uint32_t)(x + 1u) * (uint32_t)c_span_q12) / SSTV_R36_WIDTH);
        y_dst[x] = rx_sample_pixel_u8(ctx, ctx->anchor_seq, yt0, yt1);
        c_dst[x] = rx_sample_pixel_u8(ctx, ctx->anchor_seq, ct0, ct1);
    }

    if (!is_odd) {
        uint32_t i;
        for (i = 0u; i < SSTV_R36_WIDTH; ++i) {
            ctx->last_cr[i] = ctx->even_cr[i];
        }
        ctx->have_even = 1u;
        ctx->have_last_cr = 1u;
        ctx->line_idx++;
    } else {
        uint32_t i;
        uint32_t resync_bit = ctx->need_resync_flag ? SSTV_R36_FLAG_RESYNCED : 0u;
        for (i = 0u; i < SSTV_R36_WIDTH; ++i) {
            ctx->last_cb[i] = ctx->odd_cb[i];
        }
        ctx->have_last_cb = 1u;

        if (ctx->have_even && ctx->line_idx > 0u) {
            ycbcr_line_to_rgb888(ctx->even_y, ctx->odd_cb, ctx->even_cr, ctx->rgb_out);
            ctx->lines_emitted++;
            if (ctx->on_line) {
                ctx->on_line(ctx->line_idx - 1u, ctx->rgb_out, base_flags | resync_bit, ctx->user);
            }
            resync_bit = 0u;
            ctx->need_resync_flag = 0u;
            ctx->have_even = 0u;
        }

        if (!ctx->have_last_cr) {
            fill_u8(ctx->last_cr, 128u, SSTV_R36_WIDTH);
        }
        ycbcr_line_to_rgb888(ctx->odd_y, ctx->odd_cb, ctx->last_cr, ctx->rgb_out);
        ctx->lines_emitted++;
        {
            const uint32_t done_bit = ctx->line_idx != SSTV_R36_HEIGHT - 1u ? 0u :
                ctx->late_lock ? SSTV_R36_FLAG_FRAME_PARTIAL : SSTV_R36_FLAG_FRAME_DONE;
            if (ctx->on_line) {
                ctx->on_line(ctx->line_idx, ctx->rgb_out, base_flags | resync_bit | done_bit, ctx->user);
            }
            ctx->need_resync_flag = 0u;
        }
        ctx->line_idx++;
    }
}

static void rx_decode_m2_line(sstv_r36_rx_t *ctx, int32_t line_len_q12, uint32_t flags)
{
    static const uint8_t channel_order[] = {1, 2, 0};
    const int32_t scan = M2_SCAN_Q12 + (line_len_q12 - M2_LINE_Q12) / 3;
    int32_t start = ctx->anchor_frac_q12 + M2_PORCH_Q12;
    for (unsigned pass = 0; pass < 3; ++pass) {
        const unsigned channel = channel_order[pass];
        int32_t t0 = start;
        for (unsigned x = 0; x < M2_SOURCE_PIXELS; ++x) {
            const int32_t t1 = start + (int32_t)((x + 1u) * (uint32_t)scan / M2_SOURCE_PIXELS);
            const uint8_t pixel = rx_sample_pixel_u8(ctx, ctx->anchor_seq, t0, t1);
            ctx->rgb_out[x * 6u + channel] = pixel;
            ctx->rgb_out[x * 6u + 3u + channel] = pixel;
            t0 = t1;
        }
        start += scan + M2_PORCH_Q12;
    }
    if (ctx->line_idx == SSTV_M2_HEIGHT - 1u)
        flags |= SSTV_R36_FLAG_FRAME_DONE;
    if (ctx->on_line)
        ctx->on_line(ctx->line_idx, ctx->rgb_out, flags, ctx->user);
    ctx->line_idx++;
    ctx->lines_emitted++;
}

static void rx_process_m2(sstv_r36_rx_t *ctx, uint64_t now)
{
    const int32_t nominal = ctx->anchor_frac_q12 + ctx->line_period_q12;
    const uint64_t expected = ctx->anchor_seq + (uint64_t)(nominal >> 12);
    if (ctx->line_idx == SSTV_M2_HEIGHT - 1u) {
        /* At EOF there is no next sync. Allow a one-millisecond phase error
           when deciding whether the final color scan has arrived. */
        if (now + M2_SYNC_SAMPLES + R36_FIR_HALF + 16u >= expected) {
            rx_decode_m2_line(ctx, ctx->line_period_q12, SSTV_R36_FLAG_SYNC_OK);
            rx_reset_hunt(ctx);
        }
        return;
    }
    if (now < expected + 80u)
        return;

    uint64_t measured = 0;
    int32_t next = nominal;
    uint32_t flags = 0;
    if (rx_find_m2_sync(ctx, expected, 48, &measured)) {
        const int32_t error = (int32_t)((int64_t)measured - (int64_t)expected) * 4096 - (nominal & 4095);
        next += error / 2;
        ctx->line_period_q12 = clamp_i32(ctx->line_period_q12 + error / 16,
                                         M2_LINE_Q12 - M2_LINE_TOL, M2_LINE_Q12 + M2_LINE_TOL);
        const int32_t sync = rx_mean_comp_q2(ctx, measured - 56u, measured - 20u);
        if (abs_i32(sync - 4800) <= 240) {
            const int32_t adjustment = clamp_i32((sync - 4800) / 8, -4, 4);
            ctx->df_q2 = (int16_t)clamp_i32(ctx->df_q2 + adjustment, R36_MIN_AFC_Q2, R36_MAX_AFC_Q2);
        }
        flags = SSTV_R36_FLAG_SYNC_OK;
        if (ctx->missed_syncs || ctx->need_resync_flag)
            flags |= SSTV_R36_FLAG_RESYNCED;
        ctx->missed_syncs = ctx->need_resync_flag = 0;
    } else if (++ctx->missed_syncs >= 3u) {
        if (ctx->env_lpf < R36_MIN_PWR_GATE) {
            rx_emit_partial(ctx);
            rx_reset_hunt(ctx);
        } else {
            ctx->state = RX_STATE_RESYNC_LINE;
            ctx->resync_min_seq = now + 64u;
            ctx->state_start_seq = now;
        }
        return;
    }
    rx_decode_m2_line(ctx, next - ctx->anchor_frac_q12, flags);
    ctx->anchor_seq += (uint64_t)(next >> 12);
    ctx->anchor_frac_q12 = next & 4095;
}

static void rx_process_sample_fsm(sstv_r36_rx_t *ctx, uint64_t c_seq)
{
    int32_t f16_q2 = ctx->sum16 >> 4u;
    int32_t f64_q2 = ctx->sum64 >> 6u;
    int32_t f16_comp = f16_q2 - (int32_t)ctx->df_q2;

    switch (ctx->state) {
    case RX_STATE_HUNT_LEADER:
        if (ctx->tone_run >= R36_LEADER_MIN && ctx->env_lpf >= R36_MIN_PWR_GATE &&
                   f16_comp >= 4200 && f16_comp < 5600) {
            /* Transition down from 1900 Hz leader into ~1200 Hz break/start */
            uint64_t edge = c_seq;
            uint32_t back;
            for (back = 1u; back <= 24u && back < c_seq; ++back) {
                if (rx_freq_comp_at(ctx, c_seq - back) >= 6200) {
                    edge = c_seq - back + 1u;
                    break;
                }
            }
            ctx->state = RX_STATE_BREAK_OR_START;
            ctx->state_start_seq = edge;
            ctx->tone_run = 1u;
            ctx->leader_drop_cnt = 0u;
        } else if (ctx->env_lpf >= R36_MIN_PWR_GATE &&
                   (int32_t)f64_q2 >= R36_LEADER_Q2 + R36_MIN_AFC_Q2 - 40 &&
                   (int32_t)f64_q2 <= R36_LEADER_Q2 + R36_MAX_AFC_Q2 + 40 &&
                   abs_i32((int32_t)f16_q2 - (int32_t)f64_q2) <= R36_LEADER_TOL_Q2 &&
                   (!ctx->tone_run || abs_i32((int32_t)f64_q2 - ctx->leader_q2) <= R36_LEADER_TOL_Q2)) {
            if (ctx->tone_run == 0u)
                ctx->leader_q2 = (uint16_t)f64_q2;
            ctx->leader_drop_cnt = 0u;
            if (ctx->tone_run < R36_LEADER_SAMPLES) {
                ctx->tone_run++;
                ctx->tone_sum += (int32_t)f64_q2;
                if (ctx->tone_run >= R36_LEADER_MIN)
                    ctx->df_q2 = (int16_t)clamp_i32(ctx->tone_sum / (int32_t)ctx->tone_run - R36_LEADER_Q2,
                                                    R36_MIN_AFC_Q2, R36_MAX_AFC_Q2);
            }
        } else if (ctx->tone_run >= R36_LEADER_MIN && ctx->env_lpf >= R36_MIN_PWR_GATE &&
                   ctx->leader_drop_cnt < R36_LEADER_EDGE_HOLD) {
            ctx->leader_drop_cnt++;
        } else {
            ctx->tone_run = 0u;
            ctx->tone_sum = 0;
            ctx->df_q2 = 0;
            ctx->leader_drop_cnt = 0u;
        }
        if (ctx->state == RX_STATE_HUNT_LEADER && ctx->tone_run < R36_LEADER_MIN)
            rx_hunt_scanline(ctx, c_seq);
        break;

    case RX_STATE_BREAK_OR_START:
    {
        uint64_t elapsed = c_seq - ctx->state_start_seq;
        if (f16_comp >= 6400) {
            /* Rose back toward 1900 Hz: check if this was the 10 ms Break (4..22 ms) */
            if (elapsed >= 64u && elapsed <= 352u) {
                ctx->state = RX_STATE_LEADER2;
                ctx->tone_run = 0u;
                ctx->tone_sum = 0;
                ctx->leader_drop_cnt = 0u;
                ctx->state_start_seq = c_seq;
            } else {
                rx_reset_hunt(ctx);
            }
        } else if (elapsed >= 360u) {
            /* Stayed below 1600 Hz for > 22.5 ms: this is the 30 ms VIS Start bit */
            ctx->vis_t0_seq = ctx->state_start_seq + R36_VIS_BIT_SAMPLES;
            ctx->state = RX_STATE_VIS;
        }
        break;
    }

    case RX_STATE_LEADER2:
        if (ctx->env_lpf >= R36_MIN_PWR_GATE &&
            abs_i32((int32_t)f64_q2 - ctx->df_q2 - R36_LEADER_Q2) <= R36_LEADER_TOL_Q2) {
            if (ctx->tone_run == 0u) {
                ctx->tone_sum = 0;
            }
            ctx->leader_drop_cnt = 0u;
            ctx->tone_run++;
            if (ctx->tone_run <= 4800u) {
                ctx->tone_sum += (int32_t)f64_q2;
            }
            if (ctx->tone_run >= 800u) {
                uint32_t denom = (ctx->tone_run <= 4800u) ? ctx->tone_run : 4800u;
                int32_t mean_q2 = ctx->tone_sum / (int32_t)denom;
                ctx->df_q2 = (int16_t)clamp_i32(mean_q2 - R36_LEADER_Q2, R36_MIN_AFC_Q2, R36_MAX_AFC_Q2);
            }
        } else if (ctx->tone_run >= 800u && ctx->env_lpf >= R36_MIN_PWR_GATE &&
                   f16_comp >= 4200 && f16_comp < 5600) {
            uint64_t edge = c_seq;
            uint32_t back;
            for (back = 1u; back <= 24u && back < c_seq; ++back) {
                if (rx_freq_comp_at(ctx, c_seq - back) >= 6200) {
                    edge = c_seq - back + 1u;
                    break;
                }
            }
            ctx->vis_t0_seq = edge + R36_VIS_BIT_SAMPLES;
            ctx->state = RX_STATE_VIS;
            ctx->tone_run = 0u;
            ctx->leader_drop_cnt = 0u;
        } else if (ctx->tone_run >= 800u && ctx->env_lpf >= R36_MIN_PWR_GATE &&
                   ctx->leader_drop_cnt < R36_LEADER_EDGE_HOLD) {
            ctx->leader_drop_cnt++;
        } else {
            rx_reset_hunt(ctx);
        }
        break;

    case RX_STATE_VIS:
        if (c_seq >= ctx->vis_t0_seq + 9u * R36_VIS_BIT_SAMPLES) {
            int32_t start_mean = rx_mean_comp_q2(ctx, ctx->vis_t0_seq - 380u, ctx->vis_t0_seq - 100u);
            int32_t stop_mean  = rx_mean_comp_q2(ctx, ctx->vis_t0_seq + 8u * R36_VIS_BIT_SAMPLES + 100u,
                                                 ctx->vis_t0_seq + 8u * R36_VIS_BIT_SAMPLES + 380u);
            uint32_t vis7 = 0u;
            uint32_t ones = 0u;
            uint32_t parity_bit = 0u;
            uint8_t valid = 1u;
            uint32_t b;

            if (start_mean < 4240 || start_mean > 5360 || stop_mean < 4240 || stop_mean > 5360) {
                valid = 0u;
            }
            for (b = 0u; b < 8u && valid; ++b) {
                uint64_t b0 = ctx->vis_t0_seq + b * R36_VIS_BIT_SAMPLES + 100u;
                uint64_t b1 = ctx->vis_t0_seq + b * R36_VIS_BIT_SAMPLES + 380u;
                int32_t bm = rx_mean_comp_q2(ctx, b0, b1);
                if (bm < 3960 || bm > 5640) {
                    valid = 0u;
                } else {
                    uint32_t bit = (bm < 4800) ? 1u : 0u; /* 1100 Hz = 1, 1300 Hz = 0 */
                    if (b < 7u) {
                        vis7 |= (bit << b);
                        ones += bit;
                    } else {
                        parity_bit = bit;
                    }
                }
            }

            ctx->vis_code = valid && (ones & 1u) == parity_bit ? (uint8_t)vis7 : SSTV_VIS_INVALID;
            if (ctx->vis_code != SSTV_R36_VIS_CODE && ctx->vis_code != SSTV_M2_VIS_CODE) {
                if (ctx->on_line) {
                    ctx->on_line(0u, NULL, SSTV_R36_FLAG_BAD_VIS, ctx->user);
                }
                rx_reset_hunt(ctx);
            } else {
                ctx->state = RX_STATE_SYNC0;
            }
        }
        break;

    case RX_STATE_SYNC0:
    {
        const int martin = ctx->vis_code == SSTV_M2_VIS_CODE;
        const unsigned sync_samples = martin ? M2_SYNC_SAMPLES : R36_SYNC_SAMPLES;
        uint64_t nom_sync0 = ctx->vis_t0_seq + 9u * R36_VIS_BIT_SAMPLES + sync_samples;
        if (c_seq >= nom_sync0 + 88u) {
            uint64_t s0 = nom_sync0;
            int32_t f0 = 0;
            if (martin)
                rx_find_m2_sync(ctx, nom_sync0, 64, &s0);
            else
                rx_find_sync_edge(ctx, nom_sync0, 72, &s0, &f0);
            rx_start_frame(ctx, s0, f0, ctx->vis_code, 0u);
        }
        break;
    }

    case RX_STATE_DECODE:
        if (ctx->mode == SSTV_M2_VIS_CODE) {
            rx_process_m2(ctx, c_seq);
        } else if (ctx->line_idx == (SSTV_R36_HEIGHT - 1u)) {
            int32_t end_q12 = ctx->anchor_frac_q12 + ctx->line_period_q12;
            uint64_t exp_end = ctx->anchor_seq + (uint64_t)(end_q12 >> 12);
            int32_t exp_frac = end_q12 & 4095;
            /* Complete on the last Cb burst even when there is no trailing
               sync or audio after the frame. c_seq lags the PCM input. */
            if (c_seq + R36_SYNC_SAMPLES + R36_FIR_HALF + 5u >= exp_end) {
                rx_decode_scanline(ctx, exp_end, exp_frac, 1u);
                rx_reset_hunt(ctx);
            }
        } else {
            int32_t exp_q12 = ctx->anchor_frac_q12 + ctx->line_period_q12;
            uint64_t exp_seq = ctx->anchor_seq + (uint64_t)(exp_q12 >> 12);
            int32_t exp_frac = exp_q12 & 4095;

            if (c_seq == exp_seq + 96u) {
                uint64_t meas_seq = 0u;
                int32_t meas_frac = 0;
                if (rx_find_sync_edge(ctx, exp_seq, 72, &meas_seq, &meas_frac)) {
                    int32_t err_q12 = ((int32_t)(meas_seq - exp_seq) << 12) + (meas_frac - exp_frac);
                    int32_t next_q12 = exp_frac + (err_q12 >> 1);
                    uint64_t next_seq = exp_seq;
                    int32_t sync_f;

                    while (next_q12 < 0) {
                        next_q12 += 4096;
                        next_seq--;
                    }
                    while (next_q12 >= 4096) {
                        next_q12 -= 4096;
                        next_seq++;
                    }
                    ctx->line_period_q12 = clamp_i32(ctx->line_period_q12 + (err_q12 >> 4),
                                                     R36_LINE_PERIOD_MIN, R36_LINE_PERIOD_MAX);
                    sync_f = rx_mean_comp_q2(ctx, meas_seq - 112u, meas_seq - 32u);
                    if (sync_f >= 4560 && sync_f <= 5040) {
                        int32_t df_err = sync_f - 4800;
                        ctx->df_q2 = (int16_t)clamp_i32((int32_t)ctx->df_q2 + clamp_i32(df_err >> 3, -4, 4),
                                                        R36_MIN_AFC_Q2, R36_MAX_AFC_Q2);
                    }
                    ctx->missed_syncs = 0u;
                    rx_decode_scanline(ctx, next_seq, next_q12, 1u);
                    if (ctx->state == RX_STATE_DECODE) {
                        ctx->anchor_seq = next_seq;
                        ctx->anchor_frac_q12 = next_q12;
                    }
                }
            } else if (c_seq >= exp_seq + 528u) {
                /* Narrow window did not lock; try wide +/-30 ms window for inserted/dropped samples */
                uint64_t meas_seq = 0u;
                int32_t meas_frac = 0;
                if (rx_find_sync_edge(ctx, exp_seq, 480, &meas_seq, &meas_frac)) {
                    ctx->need_resync_flag = 1u;
                    ctx->missed_syncs = 0u;
                    rx_decode_scanline(ctx, meas_seq, meas_frac, 1u);
                    if (ctx->state == RX_STATE_DECODE) {
                        ctx->anchor_seq = meas_seq;
                        ctx->anchor_frac_q12 = meas_frac;
                    }
                } else if (ctx->late_lock && ctx->env_lpf < R36_MIN_PWR_GATE) {
                    /* The last captured row has no following sync. Finish
                       it at the estimated boundary, then stop at silence. */
                    rx_decode_scanline(ctx, exp_seq, exp_frac, 0u);
                    rx_emit_partial(ctx);
                    rx_reset_hunt(ctx);
                } else {
                    ctx->missed_syncs++;
                    if (ctx->missed_syncs >= 3u) {
                        if (ctx->env_lpf < R36_MIN_PWR_GATE) {
                            rx_emit_partial(ctx);
                            rx_reset_hunt(ctx);
                        } else {
                            ctx->state = RX_STATE_RESYNC_LINE;
                            ctx->resync_min_seq = c_seq + 48u;
                            ctx->state_start_seq = c_seq;
                        }
                    } else {
                        rx_decode_scanline(ctx, exp_seq, exp_frac, 0u);
                        if (ctx->state == RX_STATE_DECODE) {
                            ctx->anchor_seq = exp_seq;
                            ctx->anchor_frac_q12 = exp_frac;
                        }
                    }
                }
            }
        }
        break;

    case RX_STATE_RESYNC_LINE:
        if (c_seq >= ctx->resync_min_seq) {
            uint64_t cand_seq = c_seq - 48u;
            uint64_t meas_seq = 0u;
            int32_t meas_frac = 0;
            const int found = ctx->mode == SSTV_M2_VIS_CODE
                ? rx_find_m2_sync(ctx, cand_seq, 0, &meas_seq)
                : rx_find_sync_edge(ctx, cand_seq, 0, &meas_seq, &meas_frac);
            if (found) {
                ctx->anchor_seq = meas_seq;
                ctx->anchor_frac_q12 = meas_frac;
                ctx->missed_syncs = 0u;
                ctx->need_resync_flag = 1u;
                ctx->align_sep_parity = ctx->mode == SSTV_R36_VIS_CODE;
                ctx->state = RX_STATE_DECODE;
            } else if ((c_seq - ctx->state_start_seq) >= 38400u) {
                rx_emit_partial(ctx);
                rx_reset_hunt(ctx);
            }
        }
        break;

    default:
        rx_reset_hunt(ctx);
        break;
    }
}

void sstv_r36_rx_init(sstv_r36_rx_t *ctx, sstv_r36_line_cb_t on_line, void *user)
{
    if (!ctx) {
        return;
    }
    zero_bytes(ctx, sizeof(*ctx));
    ctx->on_line = on_line;
    ctx->user = user;
    ctx->vis_code = SSTV_VIS_NONE;
    ctx->line_period_q12 = R36_LINE_PERIOD_NOM;
}

void sstv_r36_rx_flush(sstv_r36_rx_t *ctx)
{
    if (!ctx) {
        return;
    }
    if (ctx->state == RX_STATE_DECODE || ctx->state == RX_STATE_RESYNC_LINE) {
        if (ctx->mode == SSTV_M2_VIS_CODE) {
            if (ctx->state == RX_STATE_DECODE && ctx->line_idx == SSTV_M2_HEIGHT - 1u)
                rx_process_m2(ctx, ctx->ring_head_seq);
            if (ctx->state == RX_STATE_HUNT_LEADER)
                return;
        } else if (ctx->line_idx == (SSTV_R36_HEIGHT - 1u)) {
            int32_t end_q12 = ctx->anchor_frac_q12 + ctx->line_period_q12;
            uint64_t exp_end = ctx->anchor_seq + (uint64_t)(end_q12 >> 12);
            int32_t exp_frac = end_q12 & 4095;
            if (ctx->ring_head_seq + R36_SYNC_SAMPLES + R36_FIR_HALF + 17u >= exp_end) {
                rx_decode_scanline(ctx, exp_end, exp_frac, 1u);
                rx_reset_hunt(ctx);
                return;
            }
        }
        rx_emit_partial(ctx);
    }
    rx_reset_hunt(ctx);
}

int sstv_r36_rx_feed(sstv_r36_rx_t *ctx,
                     const int16_t *pcm16,
                     size_t n_samples,
                     uint64_t sample_seq)
{
    size_t i;

    if (!ctx) {
        return SSTV_R36_RX_ERR_ARG;
    }
    if (n_samples == 0u) {
        sstv_r36_rx_flush(ctx);
        return SSTV_R36_RX_OK;
    }
    if (!pcm16) {
        return SSTV_R36_RX_ERR_ARG;
    }

    if (ctx->seq_valid && sample_seq != ctx->expected_seq) {
        rx_reset_fir(ctx);
        if (sample_seq < ctx->expected_seq) {
            if (ctx->state == RX_STATE_DECODE || ctx->state == RX_STATE_RESYNC_LINE) {
                rx_emit_partial(ctx);
            }
            rx_reset_hunt(ctx);
        } else {
            uint64_t gap = sample_seq - ctx->expected_seq;
            if (ctx->state == RX_STATE_DECODE || ctx->state == RX_STATE_RESYNC_LINE) {
                if (gap >= R36_MAX_RECOVER_GAP) {
                    rx_emit_partial(ctx);
                    rx_reset_hunt(ctx);
                } else {
                    const int martin = ctx->mode == SSTV_M2_VIS_CODE;
                    const unsigned period = martin ? M2_LINE_Q12 >> 12 : R36_LINE_SAMPLES;
                    const unsigned height = martin ? SSTV_M2_HEIGHT : SSTV_R36_HEIGHT;
                    const uint16_t approx_lines = (uint16_t)(((uint32_t)gap + period / 2u) / period);
                    if (ctx->have_even && ctx->on_line && ctx->line_idx > 0u) {
                        const uint8_t *cb = ctx->have_last_cb ? ctx->last_cb : NULL;
                        if (!cb) {
                            fill_u8(ctx->odd_cb, 128u, SSTV_R36_WIDTH);
                            cb = ctx->odd_cb;
                        }
                        ycbcr_line_to_rgb888(ctx->even_y, cb, ctx->even_cr, ctx->rgb_out);
                        ctx->lines_emitted++;
                        ctx->on_line(ctx->line_idx - 1u, ctx->rgb_out,
                                     SSTV_R36_FLAG_SYNC_OK | SSTV_R36_FLAG_RESYNCED,
                                     ctx->user);
                        ctx->have_even = 0u;
                    }
                    if ((uint32_t)ctx->line_idx + (uint32_t)approx_lines >= height) {
                        rx_emit_partial(ctx);
                        rx_reset_hunt(ctx);
                    } else {
                        ctx->line_idx = (uint16_t)(ctx->line_idx + approx_lines);
                        ctx->need_resync_flag = 1u;
                        ctx->align_sep_parity = !martin;
                        ctx->state = RX_STATE_RESYNC_LINE;
                        ctx->resync_min_seq = sample_seq + 64u;
                        ctx->state_start_seq = sample_seq;
                    }
                }
            } else {
                rx_reset_hunt(ctx);
            }
        }
        ctx->ring_head_seq = sample_seq + R36_FIR_HALF;
    } else if (!ctx->seq_valid) {
        ctx->ring_head_seq = sample_seq + R36_FIR_HALF;
    }

    ctx->seq_valid = 1u;

    for (i = 0u; i < n_samples; ++i) {
        uint8_t p = ctx->fir_pos;
        ctx->fir_hist[p] = pcm16[i];
        ctx->fir_pos = (uint8_t)((ctx->fir_pos + 1u) & R36_FIR_MASK);
        if (ctx->fir_valid < SSTV_R36_FIR_RING - 1) {
            ctx->fir_valid++;
        }

        if (ctx->fir_valid == SSTV_R36_FIR_RING - 1) {
            uint8_t c_pos = (uint8_t)((ctx->fir_pos - SSTV_R36_FIR_RING / 2) & R36_FIR_MASK);
            int32_t acc_i = (int32_t)R36_H_I_HALF[0] * (int32_t)ctx->fir_hist[c_pos];
            int32_t acc_q = 0;
            uint32_t k;
            int32_t cur_i, cur_q;

            for (k = 1u; k <= R36_FIR_HALF; ++k) {
                int32_t older = (int32_t)ctx->fir_hist[(c_pos - k) & R36_FIR_MASK];
                int32_t newer = (int32_t)ctx->fir_hist[(c_pos + k) & R36_FIR_MASK];
                acc_i += (int32_t)R36_H_I_HALF[k] * (older + newer);
                acc_q += (int32_t)R36_H_Q_HALF[k - 1u] * (older - newer);
            }
            cur_i = acc_i >> R36_IQ_SHIFT;
            cur_q = acc_q >> R36_IQ_SHIFT;
            /* Power has four fractional bits. Accumulate before dividing so
               the envelope can rise even when every input sample is small. */
            const uint64_t power = ((int64_t)cur_i * cur_i + (int64_t)cur_q * cur_q) >> 12;
            const uint32_t pwr = power > R36_PWR_MAX ? R36_PWR_MAX : (uint32_t)power;
            ctx->env_lpf = ctx->env_lpf - (ctx->env_lpf >> R36_ENV_SHIFT) + pwr;

            {
                int64_t d_i = (int64_t)cur_i * ctx->prev_i + (int64_t)cur_q * ctx->prev_q;
                int64_t d_q = (int64_t)cur_q * ctx->prev_i - (int64_t)cur_i * ctx->prev_q;
                /* Keep signed phase steps. Rectifying its negative steps
                   biases a tone upward when a strong harmonic is present. */
                const int16_t ang = (int16_t)atan2_u16(d_q, d_i);
                const int32_t freq_q2 = ((int32_t)ang * 16000 + 8192) >> 14u;
                uint64_t c_seq = ctx->ring_head_seq;
                uint32_t widx = (uint32_t)c_seq & (SSTV_R36_HIST_LEN - 1u);

                ctx->sum16 += freq_q2 - ctx->freq_ring[(widx - 16u) & (SSTV_R36_HIST_LEN - 1u)];
                ctx->sum64 += freq_q2 - ctx->freq_ring[(widx - 64u) & (SSTV_R36_HIST_LEN - 1u)];
                ctx->freq_ring[widx] = (int16_t)freq_q2;
                ctx->ring_head_seq = c_seq + 1u;

                rx_process_sample_fsm(ctx, c_seq);
            }

            ctx->prev_i = cur_i;
            ctx->prev_q = cur_q;
        }
    }

    ctx->expected_seq = sample_seq + (uint64_t)n_samples;
    return (ctx->state == RX_STATE_DECODE || ctx->state == RX_STATE_RESYNC_LINE)
               ? SSTV_R36_RX_FRAME_ACTIVE
               : SSTV_R36_RX_OK;
}

/* ------------------------------------------------------------------------- */
/* TX Implementation                                                         */
/* ------------------------------------------------------------------------- */

static uint32_t tx_hz_to_inc(uint32_t f_hz)
{
    /* round(f_hz * 2^32 / 16000) without 64-bit division */
    return f_hz * 268435u + (f_hz * 57u + 62u) / 125u;
}

static uint32_t tx_val_to_inc(uint8_t val)
{
    /* round((1500 + 800 * val / 255) * 2^32 / 16000) */
    uint32_t v = (uint32_t)val;
    return 402653184u + v * 842150u + (v * 9u + 10u) / 20u;
}

static int16_t tx_sin_q15(uint32_t phase)
{
    uint32_t q = phase >> 30u;
    uint32_t p = (phase >> 22u) & 255u;
    uint32_t f = (phase >> 14u) & 255u;
    int32_t s0, s1, v;

    if (q & 1u) {
        uint32_t idx = 256u - p;
        s0 = (int32_t)R36_SIN_Q15[idx];
        s1 = (int32_t)R36_SIN_Q15[idx - 1u];
    } else {
        s0 = (int32_t)R36_SIN_Q15[p];
        s1 = (int32_t)R36_SIN_Q15[p + 1u];
    }
    v = s0 + (((s1 - s0) * (int32_t)f) >> 8);
    if (q >= 2u) {
        v = -v;
    }
    return (int16_t)v;
}

static uint32_t tx_vis_tone_hz(uint8_t step)
{
    /* Robot 36 VIS = 0x08 (0b0001000), even parity bit = 1 (1100 Hz) */
    if (step == 0u || step == 9u) {
        return 1200u; /* Start / Stop */
    }
    if (step == 8u) {
        return 1100u; /* Even parity = 1 */
    }
    {
        uint32_t bit = ((unsigned)SSTV_R36_VIS_CODE >> (step - 1u)) & 1u;
        return bit ? 1100u : 1300u;
    }
}

static void rgb888_row_to_ycbcr(const uint8_t *rgb,
                                uint8_t *y_out,
                                uint8_t *cb_out,
                                uint8_t *cr_out)
{
    size_t x;
    for (x = 0u; x < SSTV_R36_WIDTH; ++x) {
        int32_t r = (int32_t)rgb[x * 3u + 0u];
        int32_t g = (int32_t)rgb[x * 3u + 1u];
        int32_t b = (int32_t)rgb[x * 3u + 2u];
        int32_t y  = (9798 * r + 19235 * g + 3736 * b + 16384) >> 15;
        int32_t cb = (-5529 * r - 10855 * g + 16384 * b + (128 << 15) + 16384) >> 15;
        int32_t cr = (16384 * r - 13720 * g - 2664 * b + (128 << 15) + 16384) >> 15;
        y_out[x]  = clamp_u8(y);
        cb_out[x] = clamp_u8(cb);
        cr_out[x] = clamp_u8(cr);
    }
}

static int tx_load_pair(sstv_r36_tx_t *ctx, uint16_t even_line)
{
    size_t x;

    if (!ctx->fetch_row) {
        return -1;
    }
    if (ctx->fetch_row(even_line, ctx->row_tmp, ctx->user) != 0) {
        return -1;
    }
    rgb888_row_to_ycbcr(ctx->row_tmp, ctx->y_even, ctx->cb, ctx->cr);

    if (ctx->fetch_row((uint16_t)(even_line + 1u), ctx->row_tmp, ctx->user) != 0) {
        return -1;
    }
    for (x = 0u; x < SSTV_R36_WIDTH; ++x) {
        int32_t r = (int32_t)ctx->row_tmp[x * 3u + 0u];
        int32_t g = (int32_t)ctx->row_tmp[x * 3u + 1u];
        int32_t b = (int32_t)ctx->row_tmp[x * 3u + 2u];
        int32_t y1  = (9798 * r + 19235 * g + 3736 * b + 16384) >> 15;
        int32_t cb1 = (-5529 * r - 10855 * g + 16384 * b + (128 << 15) + 16384) >> 15;
        int32_t cr1 = (16384 * r - 13720 * g - 2664 * b + (128 << 15) + 16384) >> 15;
        uint8_t u_cb1 = clamp_u8(cb1);
        uint8_t u_cr1 = clamp_u8(cr1);
        ctx->y_odd[x] = clamp_u8(y1);
        ctx->cb[x] = (uint8_t)(((uint32_t)ctx->cb[x] + (uint32_t)u_cb1 + 1u) >> 1u);
        ctx->cr[x] = (uint8_t)(((uint32_t)ctx->cr[x] + (uint32_t)u_cr1 + 1u) >> 1u);
    }
    ctx->pair_loaded = 1u;
    return 0;
}

static void tx_advance_stage(sstv_r36_tx_t *ctx)
{
    ctx->seg_pos = 0u;
    switch (ctx->stage) {
    case TX_STAGE_LEADER1:
        ctx->stage = TX_STAGE_BREAK;
        ctx->seg_len = R36_BREAK_SAMPLES;
        ctx->phase_inc = tx_hz_to_inc(1200u);
        break;
    case TX_STAGE_BREAK:
        ctx->stage = TX_STAGE_LEADER2;
        ctx->seg_len = R36_LEADER_SAMPLES;
        ctx->phase_inc = tx_hz_to_inc(1900u);
        break;
    case TX_STAGE_LEADER2:
        ctx->stage = TX_STAGE_VIS;
        ctx->vis_step = 0u;
        ctx->seg_len = R36_VIS_BIT_SAMPLES;
        ctx->phase_inc = tx_hz_to_inc(tx_vis_tone_hz(0u));
        break;
    case TX_STAGE_VIS:
        ctx->vis_step++;
        if (ctx->vis_step < 10u) {
            ctx->seg_len = R36_VIS_BIT_SAMPLES;
            ctx->phase_inc = tx_hz_to_inc(tx_vis_tone_hz(ctx->vis_step));
        } else {
            ctx->line_idx = 0u;
            ctx->pair_loaded = 0u;
            if (tx_load_pair(ctx, 0u) != 0) {
                ctx->aborted = 1u;
                ctx->stage = TX_STAGE_DONE;
            } else {
                ctx->stage = TX_STAGE_LINE_SYNC;
                ctx->seg_len = R36_SYNC_SAMPLES;
                ctx->phase_inc = tx_hz_to_inc(1200u);
            }
        }
        break;
    case TX_STAGE_LINE_SYNC:
        ctx->stage = TX_STAGE_LINE_PORCH;
        ctx->seg_len = R36_PORCH_SAMPLES;
        ctx->phase_inc = tx_hz_to_inc(1500u);
        break;
    case TX_STAGE_LINE_PORCH:
        ctx->stage = TX_STAGE_LINE_Y;
        ctx->seg_len = R36_Y_SAMPLES;
        break;
    case TX_STAGE_LINE_Y:
        ctx->stage = TX_STAGE_LINE_SEP;
        ctx->seg_len = R36_SEP_SAMPLES;
        ctx->phase_inc = tx_hz_to_inc((ctx->line_idx & 1u) ? 2300u : 1500u);
        break;
    case TX_STAGE_LINE_SEP:
        ctx->stage = TX_STAGE_LINE_CPORCH;
        ctx->seg_len = R36_CPORCH_SAMPLES;
        ctx->phase_inc = tx_hz_to_inc(1900u);
        break;
    case TX_STAGE_LINE_CPORCH:
        ctx->stage = TX_STAGE_LINE_CHROMA;
        ctx->seg_len = R36_CHROMA_SAMPLES;
        break;
    case TX_STAGE_LINE_CHROMA:
        ctx->line_idx++;
        if (ctx->line_idx >= SSTV_R36_HEIGHT) {
            ctx->stage = TX_STAGE_DONE;
            ctx->seg_len = 0u;
        } else {
            if ((ctx->line_idx & 1u) == 0u) {
                if (tx_load_pair(ctx, ctx->line_idx) != 0) {
                    ctx->aborted = 1u;
                    ctx->stage = TX_STAGE_DONE;
                    return;
                }
            }
            ctx->stage = TX_STAGE_LINE_SYNC;
            ctx->seg_len = R36_SYNC_SAMPLES;
            ctx->phase_inc = tx_hz_to_inc(1200u);
        }
        break;
    default:
        ctx->stage = TX_STAGE_DONE;
        ctx->seg_len = 0u;
        break;
    }
}

void sstv_r36_tx_init(sstv_r36_tx_t *ctx, sstv_r36_row_cb_t fetch_row, void *user)
{
    if (!ctx) {
        return;
    }
    zero_bytes(ctx, sizeof(*ctx));
    ctx->fetch_row = fetch_row;
    ctx->user = user;
    ctx->stage = TX_STAGE_LEADER1;
    ctx->seg_len = R36_LEADER_SAMPLES;
    ctx->phase_inc = tx_hz_to_inc(1900u);
}

size_t sstv_r36_tx_pull(sstv_r36_tx_t *ctx, int16_t *pcm16_out, size_t max_samples)
{
    size_t produced = 0u;

    if (!ctx || !pcm16_out || max_samples == 0u || ctx->aborted || ctx->stage == TX_STAGE_DONE) {
        return 0u;
    }

    while (produced < max_samples && ctx->stage != TX_STAGE_DONE) {
        uint32_t inc = ctx->phase_inc;
        int16_t samp;

        if (ctx->stage == TX_STAGE_LINE_Y) {
            uint32_t col = (ctx->seg_pos * 5u) / 22u;
            uint8_t val = (ctx->line_idx & 1u) ? ctx->y_odd[col] : ctx->y_even[col];
            inc = tx_val_to_inc(val);
        } else if (ctx->stage == TX_STAGE_LINE_CHROMA) {
            uint32_t col = (ctx->seg_pos * 5u) / 11u;
            uint8_t val = (ctx->line_idx & 1u) ? ctx->cb[col] : ctx->cr[col];
            inc = tx_val_to_inc(val);
        }

        samp = tx_sin_q15(ctx->phase);
        if (ctx->stage == TX_STAGE_LEADER1 && ctx->seg_pos < 16u) {
            samp = (int16_t)(((int32_t)samp * (int32_t)(ctx->seg_pos + 1u)) >> 4);
        }

        pcm16_out[produced++] = samp;
        ctx->phase += inc;
        ctx->sample_total++;
        ctx->seg_pos++;

        if (ctx->seg_pos >= ctx->seg_len) {
            tx_advance_stage(ctx);
        }
    }

    return produced;
}

void sstv_r36_rgb888_to_rgb565(const uint8_t *rgb888, uint16_t *rgb565_out, size_t n_pixels)
{
    size_t i;
    if (!rgb888 || !rgb565_out) {
        return;
    }
    for (i = 0u; i < n_pixels; ++i) {
        uint16_t r = (uint16_t)(rgb888[i * 3u + 0u] >> 3u);
        uint16_t g = (uint16_t)(rgb888[i * 3u + 1u] >> 2u);
        uint16_t b = (uint16_t)(rgb888[i * 3u + 2u] >> 3u);
        rgb565_out[i] = (uint16_t)((r << 11u) | (g << 5u) | b);
    }
}

void sstv_r36_rgb565_to_rgb888(const uint16_t *rgb565, uint8_t *rgb888_out, size_t n_pixels)
{
    size_t i;
    if (!rgb565 || !rgb888_out) {
        return;
    }
    for (i = 0u; i < n_pixels; ++i) {
        uint16_t p = rgb565[i];
        uint32_t r5 = (uint32_t)((p >> 11u) & 0x1Fu);
        uint32_t g6 = (uint32_t)((p >> 5u) & 0x3Fu);
        uint32_t b5 = (uint32_t)(p & 0x1Fu);
        rgb888_out[i * 3u + 0u] = (uint8_t)((r5 * 255u + 15u) / 31u);
        rgb888_out[i * 3u + 1u] = (uint8_t)((g6 * 255u + 31u) / 63u);
        rgb888_out[i * 3u + 2u] = (uint8_t)((b5 * 255u + 15u) / 31u);
    }
}
