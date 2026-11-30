#include "sstv_app.h"

/*
 * VFPv3-D16 Hardware-Accelerated Multi-Mode Streaming SSTV Codec & Tuning Scope:
 *   - Robot 36   (VIS  8, 320x240, YCbCr 4:2:0)
 *   - Martin M1  (VIS 44, 320x256, G-B-R)
 *   - Martin M2  (VIS 40, 320x256, G-B-R, 160 px doubled)
 *   - Scottie S1 (VIS 60, 320x256, G-B-sync-R)
 *   - Scottie S2 (VIS 56, 320x256, G-B-sync-R)
 *   - PD120      (VIS 95, 640x496 -> 320x248, Y0-Cr-Cb-Y1)
 *
 * Freestanding: zero libc/libm imports, zero mutable globals, zero 64-bit div.
 */

enum {
    TX_STAGE_LEADER1 = 0,
    TX_STAGE_BREAK,
    TX_STAGE_LEADER2,
    TX_STAGE_VIS,
    TX_STAGE_SC_INIT_SYNC,
    TX_STAGE_LINE_SYNC,
    TX_STAGE_LINE_PORCH,
    TX_STAGE_LINE_Y,
    TX_STAGE_LINE_SEP,
    TX_STAGE_LINE_CPORCH,
    TX_STAGE_LINE_CHROMA,
    TX_STAGE_LINE_RGB,
    TX_STAGE_PD_Y0,
    TX_STAGE_PD_CR,
    TX_STAGE_PD_CB,
    TX_STAGE_PD_Y1,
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
    R36_FIR_HALF         = SSTV_FIR_RING / 2u - 1u,
    R36_FIR_MASK         = SSTV_FIR_RING - 1u,
    R36_MIN_AFC_Q2       = -800 * 4,
    R36_MAX_AFC_Q2       =  700 * 4,
    R36_LEADER_Q2        = 1900 * 4,
    R36_LEADER_TOL_Q2    = 80 * 4,
    R36_LEADER_MIN       = 1200u,
    R36_LEADER_EDGE_HOLD = 64u,
    R36_LATE_LAG         = 64u,
    R36_MAX_RECOVER_GAP  = 32000u,

    M_SYNC_SAMPLES       = 78u,
    M_SYNC_Q12           = 318636u,
    M_PORCH_Q12          = 37487,
    M1_SCAN_Q12          = 9596568,
    M1_LINE_Q12          = 29258285,
    M2_SCAN_Q12          = 4798284,
    M2_LINE_Q12          = 14863434,

    S_SYNC_SAMPLES       = 144u,
    S_SYNC_Q12           = 589824u,
    S_PORCH_Q12          = 98304,
    S1_SCAN_Q12          = 9059697,
    S1_LINE_Q12          = 28063826,
    S2_SCAN_Q12          = 5771362,
    S2_LINE_Q12          = 18198823,

    PD120_SYNC_SAMPLES   = 320u,
    PD120_SYNC_Q12       = 1310720u,
    PD120_PORCH_Q12      = 136315,
    PD120_SCAN_Q12       = 7969178,
    PD120_LINE_Q12       = 33323745,
    PD180_SCAN_Q12       = 11995709,
    PD180_LINE_Q12       = 49430036,
    PD290_SCAN_Q12       = 14994637,
    PD290_LINE_Q12       = 61425746
};

#define R36_MIN_PWR_GATE_F 384.0f
#define R36_PWR_MAX_F      1024.0f

typedef struct sstv_mode_spec {
    uint8_t  mode_id;
    uint8_t  vis_code;
    uint16_t height;
    uint16_t sync_samples;
    uint16_t late_tol;
    uint8_t  late_req;
    uint8_t  sync_kind;
    uint16_t src_pixels;
    int32_t  porch_q12;
    int32_t  scan_q12;
    int32_t  period_q12;
} sstv_mode_spec_t;

enum {
    SYNC_KIND_9MS    = 0u,
    SYNC_KIND_MARTIN = 1u,
    SYNC_KIND_PD20MS = 2u
};

static const sstv_mode_spec_t SSTV_SPECS[SSTV_MODE_COUNT] = {
    [SSTV_MODE_AUTO] = {
        SSTV_MODE_AUTO, SSTV_VIS_NONE, SSTV_IMG_H_R36, R36_SYNC_SAMPLES,
        40u, 3u, SYNC_KIND_9MS, SSTV_IMG_W,
        R36_PORCH_SAMPLES << 12, R36_Y_SAMPLES << 12, R36_LINE_PERIOD_NOM
    },
    [SSTV_MODE_ROBOT36] = {
        SSTV_MODE_ROBOT36, SSTV_R36_VIS_CODE, SSTV_IMG_H_R36, R36_SYNC_SAMPLES,
        40u, 3u, SYNC_KIND_9MS, SSTV_IMG_W,
        R36_PORCH_SAMPLES << 12, R36_Y_SAMPLES << 12, R36_LINE_PERIOD_NOM
    },
    [SSTV_MODE_MARTIN_M1] = {
        SSTV_MODE_MARTIN_M1, SSTV_M1_VIS_CODE, SSTV_IMG_H_STD_MAX, M_SYNC_SAMPLES,
        56u, 5u, SYNC_KIND_MARTIN, SSTV_IMG_W,
        M_PORCH_Q12, M1_SCAN_Q12, M1_LINE_Q12
    },
    [SSTV_MODE_MARTIN_M2] = {
        SSTV_MODE_MARTIN_M2, SSTV_M2_VIS_CODE, SSTV_IMG_H_STD_MAX, M_SYNC_SAMPLES,
        40u, 5u, SYNC_KIND_MARTIN, 160u,
        M_PORCH_Q12, M2_SCAN_Q12, M2_LINE_Q12
    },
    [SSTV_MODE_SCOTTIE_S1] = {
        SSTV_MODE_SCOTTIE_S1, SSTV_S1_VIS_CODE, SSTV_IMG_H_STD_MAX, S_SYNC_SAMPLES,
        56u, 4u, SYNC_KIND_9MS, SSTV_IMG_W,
        S_PORCH_Q12, S1_SCAN_Q12, S1_LINE_Q12
    },
    [SSTV_MODE_SCOTTIE_S2] = {
        SSTV_MODE_SCOTTIE_S2, SSTV_S2_VIS_CODE, SSTV_IMG_H_STD_MAX, S_SYNC_SAMPLES,
        48u, 4u, SYNC_KIND_9MS, SSTV_IMG_W,
        S_PORCH_Q12, S2_SCAN_Q12, S2_LINE_Q12
    },
    [SSTV_MODE_PD120] = {
        SSTV_MODE_PD120, SSTV_PD120_VIS_CODE, SSTV_IMG_H_PD120, PD120_SYNC_SAMPLES,
        64u, 4u, SYNC_KIND_PD20MS, SSTV_IMG_W,
        PD120_PORCH_Q12, PD120_SCAN_Q12, PD120_LINE_Q12
    },
    [SSTV_MODE_PD180] = {
        SSTV_MODE_PD180, SSTV_PD180_VIS_CODE, SSTV_IMG_H_PD180, PD120_SYNC_SAMPLES,
        72u, 4u, SYNC_KIND_PD20MS, 640u,
        PD120_PORCH_Q12, PD180_SCAN_Q12, PD180_LINE_Q12
    },
    [SSTV_MODE_PD290] = {
        SSTV_MODE_PD290, SSTV_PD290_VIS_CODE, SSTV_IMG_H_PD290, PD120_SYNC_SAMPLES,
        80u, 4u, SYNC_KIND_PD20MS, 800u,
        PD120_PORCH_Q12, PD290_SCAN_Q12, PD290_LINE_Q12
    }
};

/* Normalized 63-tap analytic BPF FIR (180-3350 Hz @ 16 kHz, Kaiser beta 4.5) */
static const float R36_H_I_F[R36_FIR_HALF + 1] = {
     6492.0f / 32768.0f,  4668.0f / 32768.0f,   899.0f / 32768.0f, -1589.0f / 32768.0f,
    -1427.0f / 32768.0f,   -55.0f / 32768.0f,   474.0f / 32768.0f,  -175.0f / 32768.0f,
     -814.0f / 32768.0f,  -615.0f / 32768.0f,   -40.0f / 32768.0f,    89.0f / 32768.0f,
     -265.0f / 32768.0f,  -497.0f / 32768.0f,  -306.0f / 32768.0f,   -21.0f / 32768.0f,
      -18.0f / 32768.0f,  -210.0f / 32768.0f,  -274.0f / 32768.0f,  -135.0f / 32768.0f,
       -7.0f / 32768.0f,   -35.0f / 32768.0f,  -123.0f / 32768.0f,  -123.0f / 32768.0f,
      -45.0f / 32768.0f,     1.0f / 32768.0f,   -22.0f / 32768.0f,   -52.0f / 32768.0f,
      -39.0f / 32768.0f,    -8.0f / 32768.0f,     2.0f / 32768.0f,    -7.0f / 32768.0f,
};

static const float R36_H_Q_F[R36_FIR_HALF] = {
    3877.0f / 32768.0f, 4817.0f / 32768.0f, 2851.0f / 32768.0f,  552.0f / 32768.0f,
     -19.0f / 32768.0f,  767.0f / 32768.0f, 1249.0f / 32768.0f,  740.0f / 32768.0f,
      28.0f / 32768.0f,  -30.0f / 32768.0f,  382.0f / 32768.0f,  530.0f / 32768.0f,
     218.0f / 32768.0f,  -88.0f / 32768.0f,  -31.0f / 32768.0f,  188.0f / 32768.0f,
     209.0f / 32768.0f,   25.0f / 32768.0f,  -93.0f / 32768.0f,  -24.0f / 32768.0f,
      79.0f / 32768.0f,   61.0f / 32768.0f,  -29.0f / 32768.0f,  -60.0f / 32768.0f,
     -13.0f / 32768.0f,   25.0f / 32768.0f,    7.0f / 32768.0f,  -24.0f / 32768.0f,
     -24.0f / 32768.0f,   -4.0f / 32768.0f,    4.0f / 32768.0f,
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

/* ---- VFP Freestanding Math & Helpers ---- */

static inline int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static inline uint8_t clamp_u8(int32_t v)
{
    if (v <= 0) return 0u;
    if (v >= 255) return 255u;
    return (uint8_t)v;
}

static inline int32_t abs_i32(int32_t v)
{
    return (v < 0) ? -v : v;
}

static inline float vfp_fabsf(float x)
{
    return (x < 0.0f) ? -x : x;
}

static inline float vfp_sinf(float angle)
{
    const float pi = 3.14159265358979323846f;
    const float two_pi = 6.28318530717958647692f;
    const float inv_two_pi = 0.15915494309189533577f;
    if (angle > pi || angle < -pi) {
        float k = (float)(int)(angle * inv_two_pi + (angle >= 0.0f ? 0.5f : -0.5f));
        angle -= k * two_pi;
    }
    if (angle > pi * 0.5f) angle = pi - angle;
    else if (angle < -pi * 0.5f) angle = -pi - angle;
    const float x2 = angle * angle;
    return angle * (1.0f + x2 * (-1.66666667e-1f + x2 * (8.33333333e-3f +
           x2 * (-1.98412698e-4f + x2 * (2.75573192e-6f - x2 * 2.50521084e-8f)))));
}

static inline float vfp_cosf(float angle)
{
    return vfp_sinf(angle + 1.5707963267948966f);
}

/* Minimax-polynomial rational atan2f (max error < 0.0002 rad, single VFP divide) */
static inline float vfp_fast_atan2f(float y, float x)
{
    const float pi = 3.14159265358979323846f;
    const float half_pi = 1.5707963267948966f;
    float ax = vfp_fabsf(x);
    float ay = vfp_fabsf(y);
    if (ax == 0.0f && ay == 0.0f)
        return 0.0f;
    float a_min = (ax < ay) ? ax : ay;
    float a_max = (ax < ay) ? ay : ax;
    float r = a_min / a_max;
    float r2 = r * r;
    float a = r * (0.9998660f + r2 * (-0.3302995f + r2 * (0.1801410f - 0.0851330f * r2)));
    if (ay > ax) a = half_pi - a;
    if (x < 0.0f) a = pi - a;
    if (y < 0.0f) a = -a;
    return a;
}

static void zero_bytes(void *dst, size_t n)
{
    uint8_t *p = (uint8_t *)dst;
    for (size_t i = 0u; i < n; ++i)
        p[i] = 0u;
}

static void fill_u8(uint8_t *dst, uint8_t val, size_t n)
{
    for (size_t i = 0u; i < n; ++i)
        dst[i] = val;
}

/* ---- Mode Table Accessors ---- */

uint8_t sstv_mode_id_from_vis(uint8_t vis_code)
{
    for (uint8_t id = SSTV_MODE_ROBOT36; id < SSTV_MODE_COUNT; ++id) {
        if (SSTV_SPECS[id].vis_code == vis_code)
            return id;
    }
    return SSTV_MODE_AUTO;
}

uint8_t sstv_mode_vis_from_id(uint8_t mode_id)
{
    return (mode_id < SSTV_MODE_COUNT) ? SSTV_SPECS[mode_id].vis_code : SSTV_VIS_NONE;
}

uint16_t sstv_mode_width_from_id(uint8_t mode_id)
{
    if (mode_id == SSTV_MODE_PD180) return 640u;
    if (mode_id == SSTV_MODE_PD290) return 800u;
    return SSTV_IMG_W;
}

uint16_t sstv_mode_height_from_id(uint8_t mode_id)
{
    return (mode_id < SSTV_MODE_COUNT) ? SSTV_SPECS[mode_id].height : SSTV_IMG_H_R36;
}

const char *sstv_mode_short_name(uint8_t mode_id)
{
    switch (mode_id) {
    case SSTV_MODE_ROBOT36:    return "R36";
    case SSTV_MODE_MARTIN_M1:  return "M1";
    case SSTV_MODE_MARTIN_M2:  return "M2";
    case SSTV_MODE_SCOTTIE_S1: return "S1";
    case SSTV_MODE_SCOTTIE_S2: return "S2";
    case SSTV_MODE_PD120:      return "PD120";
    case SSTV_MODE_PD180:      return "PD180";
    case SSTV_MODE_PD290:      return "PD290";
    default:                   return "AUTO";
    }
}

const char *sstv_mode_full_name(uint8_t mode_id)
{
    switch (mode_id) {
    case SSTV_MODE_ROBOT36:    return "ROBOT 36";
    case SSTV_MODE_MARTIN_M1:  return "MARTIN M1";
    case SSTV_MODE_MARTIN_M2:  return "MARTIN M2";
    case SSTV_MODE_SCOTTIE_S1: return "SCOTTIE S1";
    case SSTV_MODE_SCOTTIE_S2: return "SCOTTIE S2";
    case SSTV_MODE_PD120:      return "PD120";
    case SSTV_MODE_PD180:      return "PD180";
    case SSTV_MODE_PD290:      return "PD290";
    default:                   return "AUTO";
    }
}

/* ---- RX Helpers & VFP Color Conversion ---- */

static inline int32_t rx_freq_comp_at(const sstv_vfp_rx_t *ctx, uint64_t seq)
{
    return ctx->freq_ring[(uint32_t)seq & (SSTV_HIST_LEN - 1u)] - (int32_t)ctx->df_q2;
}

static int32_t rx_mean_comp_q2(const sstv_vfp_rx_t *ctx, uint64_t seq_lo, uint64_t seq_hi)
{
    if (seq_hi <= seq_lo)
        return 0;
    int32_t sum = 0;
    uint32_t cnt = 0u;
    for (uint64_t s = seq_lo; s < seq_hi; ++s) {
        sum += rx_freq_comp_at(ctx, s);
        cnt++;
    }
    return sum / (int32_t)cnt;
}

static int32_t rx_mad_comp_q2(const sstv_vfp_rx_t *ctx, uint64_t seq_lo, uint64_t seq_hi,
                              int32_t ref_q2, uint32_t step)
{
    if (seq_hi <= seq_lo || step == 0u)
        return 0;
    int32_t mad_sum = 0;
    uint32_t cnt = 0u;
    for (uint64_t s = seq_lo; s < seq_hi; s += (uint64_t)step) {
        mad_sum += abs_i32(rx_freq_comp_at(ctx, s) - ref_q2);
        cnt++;
    }
    return cnt ? (mad_sum / (int32_t)cnt) : 0;
}

static int32_t rx_nom_period_q12(const sstv_vfp_rx_t *ctx, uint8_t mode_id)
{
    const uint8_t idx = (mode_id < SSTV_MODE_COUNT) ? mode_id : SSTV_MODE_ROBOT36;
    const int32_t base = SSTV_SPECS[idx].period_q12;
    if (!ctx || !ctx->slant_ppm)
        return base;
    return base + (int32_t)((float)base * ((float)ctx->slant_ppm * 1e-6f));
}

void sstv_dsp_rx_preview_row(const sstv_vfp_rx_t *ctx, uint16_t rgb565[SSTV_IMG_W])
{
    const unsigned span = SSTV_PREVIEW_SAMP / SSTV_IMG_W;
    uint64_t seq = ctx->ring_head_seq - SSTV_PREVIEW_SAMP;
    for (unsigned x = 0u; x < SSTV_IMG_W; ++x, seq += span) {
        const int32_t hz_q2 = rx_mean_comp_q2(ctx, seq, seq + span);
        float gf = (float)(clamp_i32(hz_q2, 6000, 9200) - 6000) * (255.0f / 3200.0f);
        unsigned gray = (unsigned)(int32_t)(gf + 0.5f);
        if (gray > 255u) gray = 255u;
        uint16_t pixel = (uint16_t)(((gray & 0xF8u) << 8) | ((gray & 0xFCu) << 3) | (gray >> 3));
        rgb565[x] = pixel;
    }
}

/* VFP BT.601 YCbCr -> RGB888 */
static void ycbcr_line_to_rgb888(const uint8_t *y_buf, const uint8_t *cb_buf,
                                 const uint8_t *cr_buf, uint8_t *rgb_out, uint16_t width)
{
    for (size_t x = 0u; x < width; ++x) {
        float y  = (float)y_buf[x];
        float cb = (float)cb_buf[x] - 128.0f;
        float cr = (float)cr_buf[x] - 128.0f;
        int32_t r = (int32_t)(y + 1.402000f * cr + 0.5f);
        int32_t g = (int32_t)(y - 0.344136f * cb - 0.714136f * cr + 0.5f);
        int32_t b = (int32_t)(y + 1.772000f * cb + 0.5f);
        rgb_out[x * 3u + 0u] = clamp_u8(r);
        rgb_out[x * 3u + 1u] = clamp_u8(g);
        rgb_out[x * 3u + 2u] = clamp_u8(b);
    }
}

static void rx_reset_fir(sstv_vfp_rx_t *ctx)
{
    for (unsigned i = 0u; i < SSTV_FIR_RING; ++i)
        ctx->fir_hist[i] = 0.0f;
    ctx->fir_valid = 0u;
    ctx->fir_pos = 0u;
    ctx->prev_i = 0.0f;
    ctx->prev_q = 0.0f;
    ctx->env_lpf = 0.0f;
    ctx->sum16 = 0;
    ctx->sum64 = 0;
    zero_bytes(ctx->freq_ring, sizeof(ctx->freq_ring));
}

static void rx_reset_hunt(sstv_vfp_rx_t *ctx)
{
    ctx->state = RX_STATE_HUNT_LEADER;
    ctx->missed_syncs = 0u;
    ctx->need_resync_flag = 0u;
    ctx->align_sep_parity = 0u;
    ctx->have_even = 0u;
    ctx->have_last_cb = 0u;
    ctx->have_last_cr = 0u;
    ctx->leader_drop_cnt = 0u;
    ctx->leader_q2 = 0u;
    ctx->df_q2 = ctx->afc_fixed ? ctx->afc_manual_q2 : 0;
    ctx->tone_run = 0u;
    ctx->tone_sum = 0;
    ctx->state_start_seq = 0u;
    ctx->vis_t0_seq = 0u;
    ctx->resync_min_seq = 0u;
    zero_bytes(ctx->hunt, sizeof(ctx->hunt));
    ctx->hunt_pulse_last_seq = 0u;
    ctx->late_lock = 0u;
    ctx->late_good_syncs = 0u;
    ctx->mode = 0u;
    ctx->mode_id = SSTV_MODE_AUTO;
    ctx->anchor_seq = 0u;
    ctx->anchor_frac_q12 = 0;
    ctx->line_period_q12 = rx_nom_period_q12(ctx, ctx->mode_filter);
    ctx->line_idx = 0u;
    ctx->lines_emitted = 0u;
    ctx->seg_stage = 0u;
    ctx->scottie_have_gb = 0u;
}

static void rx_emit_partial(sstv_vfp_rx_t *ctx)
{
    if (!ctx->on_line)
        return;
    if (ctx->mode_id == SSTV_MODE_ROBOT36 && ctx->have_even) {
        const uint8_t *cb = ctx->have_last_cb ? ctx->last_cb : NULL;
        if (!cb) {
            fill_u8(ctx->odd_cb, 128u, SSTV_IMG_W);
            cb = ctx->odd_cb;
        }
        ycbcr_line_to_rgb888(ctx->even_y, cb, ctx->even_cr, ctx->rgb_out, SSTV_IMG_W);
        ctx->lines_emitted++;
        ctx->on_line((uint16_t)(ctx->line_idx - 1u), ctx->rgb_out,
                     SSTV_FLAG_SYNC_OK | SSTV_FLAG_FRAME_PARTIAL, ctx->user);
        ctx->have_even = 0u;
    } else if (ctx->lines_emitted > 0u) {
        ctx->on_line(ctx->line_idx, NULL, SSTV_FLAG_FRAME_PARTIAL, ctx->user);
    }
}

static int rx_find_sync_edge_span(const sstv_vfp_rx_t *ctx, uint64_t nom_seq,
                                  int32_t half_win, int32_t porch_hi,
                                  uint64_t *out_seq, int32_t *out_frac_q12)
{
    int32_t best_d = 0;
    int32_t best_err = 0x7FFFFFFF;
    int64_t min_avail = (ctx->ring_head_seq > (uint64_t)(SSTV_HIST_LEN - 64u))
                        ? (int64_t)(ctx->ring_head_seq - (uint64_t)(SSTV_HIST_LEN - 64u)) : 64;
    int64_t max_avail = (int64_t)ctx->ring_head_seq - (porch_hi + 8);

    for (int32_t d = -half_win; d <= half_win; ++d) {
        int64_t cand = (int64_t)nom_seq + d;
        if (cand < min_avail || cand > max_avail)
            continue;
        int32_t err = 0;
        for (int32_t k = -44; k <= -4; k += 2)
            err += abs_i32(rx_freq_comp_at(ctx, (uint64_t)(cand + k)) - 4800);
        for (int32_t k = 4; k <= porch_hi; k += 2)
            err += abs_i32(rx_freq_comp_at(ctx, (uint64_t)(cand + k)) - 6000);
        if (err < best_err) {
            best_err = err;
            best_d = d;
        }
    }
    if (best_err == 0x7FFFFFFF)
        return 0;

    uint64_t best_s = (uint64_t)((int64_t)nom_seq + best_d);
    int32_t sync_mean = rx_mean_comp_q2(ctx, best_s - 48u, best_s - 4u);
    int32_t porch_mean = rx_mean_comp_q2(ctx, best_s + 4u, best_s + (uint64_t)porch_hi);
    if (sync_mean < 4160 || sync_mean > 5440)
        return 0;
    if (porch_mean < 5440 || porch_mean > 6800 || (porch_mean - sync_mean) < 720)
        return 0;

    int32_t err_m1 = 0, err_p1 = 0;
    for (int32_t k = -44; k <= -4; k += 2) {
        err_m1 += abs_i32(rx_freq_comp_at(ctx, best_s - 1u + (uint64_t)k) - 4800);
        err_p1 += abs_i32(rx_freq_comp_at(ctx, best_s + 1u + (uint64_t)k) - 4800);
    }
    for (int32_t k = 4; k <= porch_hi; k += 2) {
        err_m1 += abs_i32(rx_freq_comp_at(ctx, best_s - 1u + (uint64_t)k) - 6000);
        err_p1 += abs_i32(rx_freq_comp_at(ctx, best_s + 1u + (uint64_t)k) - 6000);
    }
    int32_t delta_q12 = 0;
    int32_t denom = 2 * (err_m1 - 2 * best_err + err_p1);
    if (denom > 0) {
        delta_q12 = ((err_m1 - err_p1) << 12) / denom;
        delta_q12 = clamp_i32(delta_q12, -2048, 2048);
    }
    if (delta_q12 < 0) {
        *out_seq = best_s - 1u;
        *out_frac_q12 = 4096 + delta_q12;
    } else {
        *out_seq = best_s;
        *out_frac_q12 = delta_q12;
    }
    return 1;
}

static int rx_find_sync_edge(const sstv_vfp_rx_t *ctx, uint64_t nom_seq, int32_t half_win,
                             uint64_t *out_seq, int32_t *out_frac_q12)
{
    return rx_find_sync_edge_span(ctx, nom_seq, half_win, 40, out_seq, out_frac_q12);
}

static int rx_find_martin_sync(const sstv_vfp_rx_t *ctx, uint64_t expected, int half_window,
                               uint64_t *edge)
{
    int32_t best = 0x7FFFFFFF;
    for (int i = -half_window; i <= half_window; ++i) {
        const int64_t at = (int64_t)expected + i;
        if (at < 64 || (uint64_t)at + 23u >= ctx->ring_head_seq ||
            (uint64_t)at + SSTV_HIST_LEN - 64u < ctx->ring_head_seq)
            continue;
        const uint64_t seq = (uint64_t)at;
        const int32_t sync = rx_mean_comp_q2(ctx, seq - 53u, seq - 16u);
        const int32_t scan = rx_mean_comp_q2(ctx, seq + 5u, seq + 22u);
        if (abs_i32(sync - 4800) > 640 || scan - sync < 640)
            continue;
        int32_t score = 2 * abs_i32(i);
        for (int j = -18; j < 0; j += 2)
            score += abs_i32(rx_freq_comp_at(ctx, (uint64_t)(at + j)) - 4800);
        for (unsigned j = 1u; j < 17u; j += 2u) {
            const int32_t f = rx_freq_comp_at(ctx, seq + j);
            if (f < 6000) score += 6000 - f;
        }
        if (score < best) {
            best = score;
            *edge = seq;
        }
    }
    return best != 0x7FFFFFFF;
}

static int rx_porch_span_for_mode(uint8_t mode_id)
{
    if (mode_id == SSTV_MODE_SCOTTIE_S1 || mode_id == SSTV_MODE_SCOTTIE_S2) return 22;
    if (mode_id >= SSTV_MODE_PD120) return 32;
    return 40;
}

static void rx_start_frame(sstv_vfp_rx_t *ctx, uint64_t seq, int32_t frac, uint8_t mode_id, uint8_t late)
{
    if (mode_id == SSTV_MODE_AUTO || mode_id >= SSTV_MODE_COUNT) {
        rx_reset_hunt(ctx);
        return;
    }
    ctx->state = RX_STATE_DECODE;
    ctx->anchor_seq = seq;
    ctx->anchor_frac_q12 = frac;
    ctx->mode_id = mode_id;
    ctx->mode = SSTV_SPECS[mode_id].vis_code;
    ctx->line_period_q12 = rx_nom_period_q12(ctx, mode_id);
    ctx->late_lock = late;
    ctx->late_good_syncs = 0u;
    ctx->seg_stage = 0u;
    ctx->scottie_have_gb = 0u;
    ctx->line_idx = 0u;
    ctx->lines_emitted = 0u;
    ctx->missed_syncs = 0u;
    ctx->need_resync_flag = 0u;
    if (ctx->on_line) {
        const uint32_t flags = SSTV_FLAG_FRAME_START | (late ? SSTV_FLAG_LATE_LOCK : 0u);
        ctx->on_line(0u, NULL, flags, ctx->user);
    }
}

static uint8_t rx_mode_allowed(const sstv_vfp_rx_t *ctx, uint8_t mode_id)
{
    return ctx->mode_filter == SSTV_MODE_AUTO || ctx->mode_filter == mode_id;
}

static void rx_hunt_sync_pulses(sstv_vfp_rx_t *ctx, uint64_t now)
{
    if ((now & 7u) || now < 448u || ctx->env_lpf < R36_MIN_PWR_GATE_F)
        return;
    const uint64_t nom_edge = now - R36_LATE_LAG;
    if (ctx->hunt_pulse_last_seq && nom_edge < ctx->hunt_pulse_last_seq + 32u)
        return;

    const int32_t sync = rx_mean_comp_q2(ctx, nom_edge - 58u, nom_edge - 18u);
    if (sync < 3600 || sync > 5600)
        return;
    if (rx_mad_comp_q2(ctx, nom_edge - 58u, nom_edge - 18u, sync, 4u) > 560)
        return;
    const int32_t after = rx_mean_comp_q2(ctx, nom_edge + 12u, nom_edge + 36u);
    if (after - sync < 640)
        return;

    const int16_t saved_df = ctx->df_q2;

    if (rx_mode_allowed(ctx, SSTV_MODE_MARTIN_M2) || rx_mode_allowed(ctx, SSTV_MODE_MARTIN_M1)) {
        const int32_t early = rx_mean_comp_q2(ctx, nom_edge - 67u, nom_edge - 53u);
        const int32_t before = rx_mean_comp_q2(ctx, nom_edge - 111u, nom_edge - 92u);
        if (abs_i32(early - sync) <= 340 && before - sync >= 640) {
            uint64_t edge = nom_edge;
            if (!ctx->afc_fixed)
                ctx->df_q2 = (int16_t)clamp_i32(sync - 4800, R36_MIN_AFC_Q2, R36_MAX_AFC_Q2);
            if (rx_find_martin_sync(ctx, nom_edge, 12, &edge)) {
                ctx->hunt_pulse_last_seq = edge;
                for (uint8_t mid = SSTV_MODE_MARTIN_M1; mid <= SSTV_MODE_MARTIN_M2; ++mid) {
                    if (!rx_mode_allowed(ctx, mid))
                        continue;
                    sstv_hunt_slot_t *h = &ctx->hunt[mid];
                    const uint32_t period = (uint32_t)((SSTV_SPECS[mid].period_q12 + 2048) >> 12);
                    const uint32_t tol = SSTV_SPECS[mid].late_tol;
                    if (h->last_seq && edge + tol < h->last_seq + period)
                        continue;
                    const uint64_t interval = edge - h->last_seq;
                    const int matches = h->last_seq &&
                                        interval + tol >= period &&
                                        interval <= period + tol &&
                                        abs_i32(sync - h->last_q2) <= 320;
                    h->last_seq = edge;
                    h->last_q2 = (int16_t)sync;
                    h->matches = matches ? (uint8_t)(h->matches + 1u) : 1u;
                    if (h->matches >= SSTV_SPECS[mid].late_req) {
                        rx_start_frame(ctx, edge, 0, mid, 1u);
                        return;
                    }
                }
                if (ctx->hunt[SSTV_MODE_MARTIN_M2].matches >= 2u) {
                    ctx->hunt[SSTV_MODE_MARTIN_M1].matches = 0u;
                    ctx->hunt[SSTV_MODE_MARTIN_M1].last_seq = edge;
                    ctx->hunt[SSTV_MODE_MARTIN_M1].last_q2 = (int16_t)sync;
                }
                if (!ctx->afc_fixed) ctx->df_q2 = saved_df;
                return;
            }
            if (!ctx->afc_fixed) ctx->df_q2 = saved_df;
        }
    }

    if (rx_mode_allowed(ctx, SSTV_MODE_ROBOT36) ||
        rx_mode_allowed(ctx, SSTV_MODE_SCOTTIE_S1) ||
        rx_mode_allowed(ctx, SSTV_MODE_SCOTTIE_S2)) {
        const int32_t middle = rx_mean_comp_q2(ctx, nom_edge - 120u, nom_edge - 82u);
        const int32_t before = rx_mean_comp_q2(ctx, nom_edge - 188u, nom_edge - 158u);
        if (abs_i32(sync - middle) <= 280 && before - middle >= 680 &&
            rx_mad_comp_q2(ctx, nom_edge - 120u, nom_edge - 82u, middle, 4u) <= 560) {
            uint64_t edge = nom_edge;
            int32_t frac = 0;
            if (!ctx->afc_fixed)
                ctx->df_q2 = (int16_t)clamp_i32(middle - 4800, R36_MIN_AFC_Q2, R36_MAX_AFC_Q2);
            if (rx_find_sync_edge_span(ctx, nom_edge, 12, 22, &edge, &frac)) {
                ctx->hunt_pulse_last_seq = edge;
                if (rx_mode_allowed(ctx, SSTV_MODE_ROBOT36)) {
                    sstv_hunt_slot_t *hr = &ctx->hunt[SSTV_MODE_ROBOT36];
                    const uint32_t tol = SSTV_SPECS[SSTV_MODE_ROBOT36].late_tol;
                    if (!hr->last_seq || edge + tol >= hr->last_seq + R36_LINE_SAMPLES) {
                        const uint64_t interval = edge - hr->last_seq;
                        if (hr->last_seq &&
                            interval + tol >= R36_LINE_SAMPLES &&
                            interval <= R36_LINE_SAMPLES + tol &&
                            abs_i32(middle - hr->last_q2) <= 320) {
                            const uint64_t sep_start = hr->last_seq + R36_PORCH_SAMPLES + R36_Y_SAMPLES + 16u;
                            const int32_t sep = rx_mean_comp_q2(ctx, sep_start, sep_start + 40u);
                            const uint8_t odd = sep > 7600 ? 1u : 0u;
                            if (abs_i32(sep - (odd ? 9200 : 6000)) <= 520) {
                                hr->matches = (hr->matches && hr->parity != odd) ? (uint8_t)(hr->matches + 1u) : 1u;
                                hr->parity = odd;
                                if (odd && hr->matches >= SSTV_SPECS[SSTV_MODE_ROBOT36].late_req) {
                                    rx_start_frame(ctx, edge, frac, SSTV_MODE_ROBOT36, 1u);
                                    return;
                                }
                            } else {
                                hr->matches = 0u;
                            }
                        } else {
                            hr->matches = 0u;
                        }
                        hr->last_seq = edge;
                        hr->last_q2 = (int16_t)middle;
                    }
                }
                for (uint8_t mid = SSTV_MODE_SCOTTIE_S1; mid <= SSTV_MODE_SCOTTIE_S2; ++mid) {
                    if (!rx_mode_allowed(ctx, mid))
                        continue;
                    sstv_hunt_slot_t *hs = &ctx->hunt[mid];
                    const uint32_t period = (uint32_t)((SSTV_SPECS[mid].period_q12 + 2048) >> 12);
                    const uint32_t tol = SSTV_SPECS[mid].late_tol;
                    if (hs->last_seq && edge + tol < hs->last_seq + period)
                        continue;
                    const uint64_t interval = edge - hs->last_seq;
                    const int matches = hs->last_seq &&
                                        interval + tol >= period &&
                                        interval <= period + tol &&
                                        abs_i32(middle - hs->last_q2) <= 320;
                    hs->last_seq = edge;
                    hs->last_q2 = (int16_t)middle;
                    hs->matches = matches ? (uint8_t)(hs->matches + 1u) : 1u;
                    if (hs->matches >= SSTV_SPECS[mid].late_req) {
                        rx_start_frame(ctx, edge, frac, mid, 1u);
                        return;
                    }
                }
                if (ctx->hunt[SSTV_MODE_ROBOT36].matches >= 1u) {
                    ctx->hunt[SSTV_MODE_SCOTTIE_S1].matches = 0u;
                    ctx->hunt[SSTV_MODE_SCOTTIE_S2].matches = 0u;
                }
                if (!ctx->afc_fixed) ctx->df_q2 = saved_df;
                return;
            }
            if (!ctx->afc_fixed) ctx->df_q2 = saved_df;
        }
    }

    if (rx_mode_allowed(ctx, SSTV_MODE_PD120) ||
        rx_mode_allowed(ctx, SSTV_MODE_PD180) ||
        rx_mode_allowed(ctx, SSTV_MODE_PD290)) {
        const int32_t body = rx_mean_comp_q2(ctx, nom_edge - 260u, nom_edge - 160u);
        const int32_t before = rx_mean_comp_q2(ctx, nom_edge - 380u, nom_edge - 340u);
        if (abs_i32(sync - body) <= 320 && before - body >= 640 &&
            rx_mad_comp_q2(ctx, nom_edge - 260u, nom_edge - 160u, body, 8u) <= 560) {
            uint64_t edge = nom_edge;
            int32_t frac = 0;
            if (!ctx->afc_fixed)
                ctx->df_q2 = (int16_t)clamp_i32(body - 4800, R36_MIN_AFC_Q2, R36_MAX_AFC_Q2);
            if (rx_find_sync_edge_span(ctx, nom_edge, 14, 30, &edge, &frac)) {
                ctx->hunt_pulse_last_seq = edge;
                for (uint8_t mid = SSTV_MODE_PD120; mid <= SSTV_MODE_PD290; ++mid) {
                    if (!rx_mode_allowed(ctx, mid))
                        continue;
                    sstv_hunt_slot_t *hp = &ctx->hunt[mid];
                    const uint32_t period = (uint32_t)((SSTV_SPECS[mid].period_q12 + 2048) >> 12);
                    const uint32_t tol = SSTV_SPECS[mid].late_tol;
                    if (hp->last_seq && edge + tol < hp->last_seq + period)
                        continue;
                    const uint64_t interval = edge - hp->last_seq;
                    const int matches = hp->last_seq &&
                                        interval + tol >= period &&
                                        interval <= period + tol &&
                                        abs_i32(body - hp->last_q2) <= 320;
                    hp->last_seq = edge;
                    hp->last_q2 = (int16_t)body;
                    hp->matches = matches ? (uint8_t)(hp->matches + 1u) : 1u;
                    if (hp->matches >= SSTV_SPECS[mid].late_req) {
                        rx_start_frame(ctx, edge, frac, mid, 1u);
                        return;
                    }
                }
                if (!ctx->afc_fixed) ctx->df_q2 = saved_df;
                return;
            }
            if (!ctx->afc_fixed) ctx->df_q2 = saved_df;
        }
    }
}

/* VFP reciprocal-multiply pixel integration (zero integer division in pixel loop) */
static uint8_t rx_sample_pixel_u8(const sstv_vfp_rx_t *ctx, uint64_t base_seq,
                                  int32_t t0_q12, int32_t t1_q12, uint8_t clip_each)
{
    int32_t s0 = t0_q12 >> 12;
    int32_t f0 = t0_q12 & 4095;
    int32_t s1 = t1_q12 >> 12;
    int32_t f1 = t1_q12 & 4095;
    int64_t max_seq = (int64_t)ctx->ring_head_seq - 1;
    const float q2_to_u8 = 255.0f / 3200.0f;

    if (s1 <= s0) {
        int64_t idx = (int64_t)base_seq + s0;
        if (idx > max_seq) idx = max_seq;
        if (idx < 0) idx = 0;
        int32_t fc = clamp_i32(rx_freq_comp_at(ctx, (uint64_t)idx), 6000, 9200);
        return clamp_u8((int32_t)((float)(fc - 6000) * q2_to_u8 + 0.5f));
    }

    float fsum = 0.0f;
    float wsum = 0.0f;
    for (int32_t s = s0; s <= s1; ++s) {
        int32_t wi = (s == s0) ? (4096 - f0) : (s == s1 ? f1 : 4096);
        if (wi == 0)
            continue;
        int64_t idx = (int64_t)base_seq + s;
        if (idx > max_seq) idx = max_seq;
        if (idx < 0) idx = 0;
        int32_t fc = rx_freq_comp_at(ctx, (uint64_t)idx);
        if (clip_each)
            fc = clamp_i32(fc, 6000, 9200);
        float w = (float)wi;
        fsum += (float)fc * w;
        wsum += w;
    }
    if (wsum <= 0.0f)
        return 0u;
    float avg_q2 = fsum / wsum;
    if (avg_q2 < 6000.0f) avg_q2 = 6000.0f;
    if (avg_q2 > 9200.0f) avg_q2 = 9200.0f;
    return clamp_u8((int32_t)((avg_q2 - 6000.0f) * q2_to_u8 + 0.5f));
}

static void rx_sample_rgb_channel(sstv_vfp_rx_t *ctx, int32_t start_q12, int32_t scan_q12,
                                  uint16_t src_pixels, unsigned ch_offset)
{
    int32_t t0 = start_q12;
    if (src_pixels == 160u) {
        for (uint32_t x = 0u; x < 160u; ++x) {
            const int32_t t1 = start_q12 + (int32_t)(((x + 1u) * (uint32_t)scan_q12) / 160u);
            const uint8_t px = rx_sample_pixel_u8(ctx, ctx->anchor_seq, t0, t1, 0u);
            ctx->rgb_out[x * 6u + ch_offset] = px;
            ctx->rgb_out[x * 6u + 3u + ch_offset] = px;
            t0 = t1;
        }
    } else {
        for (uint32_t x = 0u; x < SSTV_IMG_W; ++x) {
            const int32_t t1 = start_q12 + (int32_t)(((x + 1u) * (uint32_t)scan_q12) / SSTV_IMG_W);
            ctx->rgb_out[x * 3u + ch_offset] = rx_sample_pixel_u8(ctx, ctx->anchor_seq, t0, t1, 0u);
            t0 = t1;
        }
    }
}

static void rx_sample_planar_channel(const sstv_vfp_rx_t *ctx, int32_t start_q12,
                                     int32_t scan_q12, uint8_t *dst_u8)
{
    uint32_t w = (ctx->mode_id < SSTV_MODE_COUNT) ? SSTV_SPECS[ctx->mode_id].src_pixels : SSTV_IMG_W;
    if (!w || w > SSTV_IMG_W_MAX) w = SSTV_IMG_W;
    int32_t t0 = start_q12;
    for (uint32_t x = 0u; x < w; ++x) {
        const int32_t t1 = start_q12 + (int32_t)(((uint64_t)(x + 1u) * (uint64_t)(uint32_t)scan_q12) / w);
        dst_u8[x] = rx_sample_pixel_u8(ctx, ctx->anchor_seq, t0, t1, 0u);
        t0 = t1;
    }
}

static void rx_decode_scanline(sstv_vfp_rx_t *ctx, uint64_t next_anchor_seq,
                               int32_t next_frac_q12, uint8_t sync_ok)
{
    int32_t line_len_q12 = ((int32_t)(next_anchor_seq - ctx->anchor_seq) << 12) +
                           (next_frac_q12 - ctx->anchor_frac_q12);
    if (line_len_q12 < (2100 << 12) || line_len_q12 > (2700 << 12))
        line_len_q12 = ctx->line_period_q12;

    int32_t q = line_len_q12 / 2400;
    int32_t rem = line_len_q12 % 2400;
    int32_t y_start_q12 = ctx->anchor_frac_q12 + q * 48 + (rem * 48) / 2400;
    int32_t y_span_q12  = q * 1408 + (rem * 1408) / 2400;
    int32_t sep_lo_q12  = ctx->anchor_frac_q12 + q * 1472 + (rem * 1472) / 2400;
    int32_t sep_hi_q12  = ctx->anchor_frac_q12 + q * 1512 + (rem * 1512) / 2400;
    int32_t c_start_q12 = ctx->anchor_frac_q12 + q * 1552 + (rem * 1552) / 2400;
    int32_t c_span_q12  = q * 704 + (rem * 704) / 2400;

    uint64_t s0 = ctx->anchor_seq + (uint64_t)(sep_lo_q12 >> 12);
    uint64_t s1 = ctx->anchor_seq + (uint64_t)(sep_hi_q12 >> 12);
    int32_t sep_f = rx_mean_comp_q2(ctx, s0, s1);
    uint8_t sep_odd = (sep_f >= 7600) ? 1u : 0u;
    if (ctx->align_sep_parity && sep_odd != (uint8_t)(ctx->line_idx & 1u)) {
        if (ctx->line_idx < (SSTV_IMG_H_R36 - 1u)) ctx->line_idx++;
        else if (ctx->line_idx > 0u) ctx->line_idx--;
    }
    ctx->align_sep_parity = 0u;
    uint8_t is_odd = (uint8_t)(ctx->line_idx & 1u);
    uint8_t *y_dst = is_odd ? ctx->odd_y : ctx->even_y;
    uint8_t *c_dst = is_odd ? ctx->odd_cb : ctx->even_cr;

    for (uint32_t x = 0u; x < SSTV_IMG_W; ++x) {
        int32_t yt0 = y_start_q12 + (int32_t)(((uint32_t)x * (uint32_t)y_span_q12) / SSTV_IMG_W);
        int32_t yt1 = y_start_q12 + (int32_t)(((uint32_t)(x + 1u) * (uint32_t)y_span_q12) / SSTV_IMG_W);
        int32_t ct0 = c_start_q12 + (int32_t)(((uint32_t)x * (uint32_t)c_span_q12) / SSTV_IMG_W);
        int32_t ct1 = c_start_q12 + (int32_t)(((uint32_t)(x + 1u) * (uint32_t)c_span_q12) / SSTV_IMG_W);
        y_dst[x] = rx_sample_pixel_u8(ctx, ctx->anchor_seq, yt0, yt1, 1u);
        c_dst[x] = rx_sample_pixel_u8(ctx, ctx->anchor_seq, ct0, ct1, 1u);
    }

    uint32_t base_flags = sync_ok ? SSTV_FLAG_SYNC_OK : 0u;
    if (!is_odd) {
        for (uint32_t i = 0u; i < SSTV_IMG_W; ++i)
            ctx->last_cr[i] = ctx->even_cr[i];
        ctx->have_even = 1u;
        ctx->have_last_cr = 1u;
        ctx->line_idx++;
    } else {
        uint32_t resync_bit = ctx->need_resync_flag ? SSTV_FLAG_RESYNCED : 0u;
        for (uint32_t i = 0u; i < SSTV_IMG_W; ++i)
            ctx->last_cb[i] = ctx->odd_cb[i];
        ctx->have_last_cb = 1u;

        if (ctx->have_even && ctx->line_idx > 0u) {
            ycbcr_line_to_rgb888(ctx->even_y, ctx->odd_cb, ctx->even_cr, ctx->rgb_out, SSTV_IMG_W);
            ctx->lines_emitted++;
            if (ctx->on_line)
                ctx->on_line((uint16_t)(ctx->line_idx - 1u), ctx->rgb_out, base_flags | resync_bit, ctx->user);
            resync_bit = 0u;
            ctx->need_resync_flag = 0u;
            ctx->have_even = 0u;
        }
        if (!ctx->have_last_cr)
            fill_u8(ctx->last_cr, 128u, SSTV_IMG_W);
        ycbcr_line_to_rgb888(ctx->odd_y, ctx->odd_cb, ctx->last_cr, ctx->rgb_out, SSTV_IMG_W);
        ctx->lines_emitted++;
        uint32_t done_bit = (ctx->line_idx != SSTV_IMG_H_R36 - 1u) ? 0u :
            (ctx->late_lock ? SSTV_FLAG_FRAME_PARTIAL : SSTV_FLAG_FRAME_DONE);
        if (ctx->on_line)
            ctx->on_line(ctx->line_idx, ctx->rgb_out, base_flags | resync_bit | done_bit, ctx->user);
        ctx->need_resync_flag = 0u;
        ctx->line_idx++;
    }
}

static void rx_process_martin(sstv_vfp_rx_t *ctx, uint64_t now)
{
    const sstv_mode_spec_t *sp = &SSTV_SPECS[ctx->mode_id];
    const int32_t nom_scan = sp->scan_q12 + (ctx->line_period_q12 - sp->period_q12) / 3;
    const int32_t g_start = ctx->anchor_frac_q12 + M_PORCH_Q12;
    const int32_t b_start = g_start + nom_scan + M_PORCH_Q12;
    const int32_t r_start = b_start + nom_scan + M_PORCH_Q12;

    if (ctx->seg_stage == 0u) {
        if (now < ctx->anchor_seq + (uint64_t)((g_start + nom_scan) >> 12) + 24u) return;
        rx_sample_rgb_channel(ctx, g_start, nom_scan, sp->src_pixels, 1u);
        ctx->seg_stage = 1u;
    }
    if (ctx->seg_stage == 1u) {
        if (now < ctx->anchor_seq + (uint64_t)((b_start + nom_scan) >> 12) + 24u) return;
        rx_sample_rgb_channel(ctx, b_start, nom_scan, sp->src_pixels, 2u);
        ctx->seg_stage = 2u;
    }

    const int32_t nominal = ctx->anchor_frac_q12 + ctx->line_period_q12;
    const uint64_t expected = ctx->anchor_seq + (uint64_t)(nominal >> 12);
    if (ctx->line_idx == sp->height - 1u) {
        if (now + M_SYNC_SAMPLES + R36_FIR_HALF + 16u >= expected) {
            rx_sample_rgb_channel(ctx, r_start, nom_scan, sp->src_pixels, 0u);
            const uint32_t flags = SSTV_FLAG_SYNC_OK |
                (ctx->late_lock ? SSTV_FLAG_FRAME_PARTIAL : SSTV_FLAG_FRAME_DONE);
            if (ctx->on_line) ctx->on_line(ctx->line_idx, ctx->rgb_out, flags, ctx->user);
            rx_reset_hunt(ctx);
        }
        return;
    }
    if (now < expected + 80u) return;

    const int32_t nom_period = rx_nom_period_q12(ctx, ctx->mode_id);
    const int32_t tol = nom_period / 200;
    uint64_t measured = 0u;
    int32_t next = nominal;
    uint32_t flags = 0u;
    if (rx_find_martin_sync(ctx, expected, 56, &measured)) {
        const int32_t error = (int32_t)((int64_t)measured - (int64_t)expected) * 4096 - (nominal & 4095);
        next += error / 2;
        ctx->line_period_q12 = clamp_i32(ctx->line_period_q12 + error / 16, nom_period - tol, nom_period + tol);
        if (!ctx->afc_fixed) {
            const int32_t sync = rx_mean_comp_q2(ctx, measured - 58u, measured - 18u);
            if (abs_i32(sync - 4800) <= 240) {
                const int32_t adj = clamp_i32((sync - 4800) / 8, -4, 4);
                ctx->df_q2 = (int16_t)clamp_i32(ctx->df_q2 + adj, R36_MIN_AFC_Q2, R36_MAX_AFC_Q2);
            }
        }
        if (ctx->late_good_syncs < 255u) ctx->late_good_syncs++;
        flags = SSTV_FLAG_SYNC_OK;
        if (ctx->missed_syncs || ctx->need_resync_flag) flags |= SSTV_FLAG_RESYNCED;
        ctx->missed_syncs = ctx->need_resync_flag = 0u;
    } else if (ctx->late_lock && ctx->env_lpf < R36_MIN_PWR_GATE_F) {
        rx_emit_partial(ctx);
        rx_reset_hunt(ctx);
        return;
    } else if (++ctx->missed_syncs >= 3u) {
        if (ctx->env_lpf < R36_MIN_PWR_GATE_F || (ctx->late_lock && ctx->late_good_syncs < 6u)) {
            if (!ctx->late_lock || ctx->late_good_syncs >= 4u) rx_emit_partial(ctx);
            rx_reset_hunt(ctx);
        } else {
            ctx->state = RX_STATE_RESYNC_LINE;
            ctx->resync_min_seq = now + 64u;
            ctx->state_start_seq = now;
            ctx->seg_stage = 0u;
        }
        return;
    }

    {
        const int32_t line_len = next - ctx->anchor_frac_q12;
        const int32_t r_scan = sp->scan_q12 + (line_len - sp->period_q12) / 3;
        rx_sample_rgb_channel(ctx, r_start, r_scan, sp->src_pixels, 0u);
    }
    if (ctx->on_line) ctx->on_line(ctx->line_idx, ctx->rgb_out, flags, ctx->user);
    ctx->line_idx++;
    ctx->lines_emitted++;
    ctx->anchor_seq += (uint64_t)(next >> 12);
    ctx->anchor_frac_q12 = next & 4095;
    ctx->seg_stage = 0u;
}

static void rx_process_scottie(sstv_vfp_rx_t *ctx, uint64_t now)
{
    const sstv_mode_spec_t *sp = &SSTV_SPECS[ctx->mode_id];
    const int32_t nom_scan = sp->scan_q12 + (ctx->line_period_q12 - sp->period_q12) / 3;
    const int32_t r_start = ctx->anchor_frac_q12 + S_PORCH_Q12;
    const int32_t g_start = r_start + nom_scan + S_PORCH_Q12;
    const int32_t b_start = g_start + nom_scan + S_PORCH_Q12;

    if (ctx->seg_stage == 0u) {
        if (now < ctx->anchor_seq + (uint64_t)((r_start + nom_scan) >> 12) + 24u) return;
        if (ctx->scottie_have_gb) {
            rx_sample_rgb_channel(ctx, r_start, nom_scan, SSTV_IMG_W, 0u);
            uint32_t flags = SSTV_FLAG_SYNC_OK;
            if (ctx->need_resync_flag) {
                flags |= SSTV_FLAG_RESYNCED;
                ctx->need_resync_flag = 0u;
            }
            if (ctx->line_idx == sp->height - 1u)
                flags |= ctx->late_lock ? SSTV_FLAG_FRAME_PARTIAL : SSTV_FLAG_FRAME_DONE;
            if (ctx->on_line) ctx->on_line(ctx->line_idx, ctx->rgb_out, flags, ctx->user);
            ctx->line_idx++;
            ctx->lines_emitted++;
            if (ctx->line_idx >= sp->height) {
                rx_reset_hunt(ctx);
                return;
            }
        }
        ctx->seg_stage = 1u;
    }

    if (ctx->seg_stage == 1u) {
        const int32_t eff_g_start = (ctx->scottie_have_gb || ctx->late_lock) ? g_start : r_start;
        if (now < ctx->anchor_seq + (uint64_t)((eff_g_start + nom_scan) >> 12) + 24u) return;
        rx_sample_rgb_channel(ctx, eff_g_start, nom_scan, SSTV_IMG_W, 1u);
        ctx->seg_stage = 2u;
    }

    const int32_t init_gap = (!ctx->scottie_have_gb && !ctx->late_lock)
                             ? (ctx->line_period_q12 - nom_scan - S_PORCH_Q12) : ctx->line_period_q12;
    const int32_t nominal = ctx->anchor_frac_q12 + init_gap;
    const uint64_t expected = ctx->anchor_seq + (uint64_t)(nominal >> 12);
    const int32_t eff_b_start = (ctx->scottie_have_gb || ctx->late_lock)
                              ? b_start : (r_start + nom_scan + S_PORCH_Q12);

    if (ctx->seg_stage == 2u) {
        if (now < ctx->anchor_seq + (uint64_t)((eff_b_start + nom_scan) >> 12) + 24u) return;
        rx_sample_rgb_channel(ctx, eff_b_start, nom_scan, SSTV_IMG_W, 2u);
        ctx->seg_stage = 3u;
    }

    if (now < expected + 88u) return;

    const int32_t nom_period = rx_nom_period_q12(ctx, ctx->mode_id);
    const int32_t tol = nom_period / 200;
    uint64_t meas_seq = 0u;
    int32_t meas_frac = 0;
    int32_t next_q12 = nominal;
    if (rx_find_sync_edge_span(ctx, expected, 72, 22, &meas_seq, &meas_frac)) {
        const int32_t err_q12 = ((int32_t)(meas_seq - expected) << 12) + (meas_frac - (nominal & 4095));
        next_q12 += err_q12 / 2;
        if (ctx->scottie_have_gb || ctx->late_lock)
            ctx->line_period_q12 = clamp_i32(ctx->line_period_q12 + err_q12 / 16, nom_period - tol, nom_period + tol);
        if (!ctx->afc_fixed) {
            const int32_t sync = rx_mean_comp_q2(ctx, meas_seq - 112u, meas_seq - 32u);
            if (abs_i32(sync - 4800) <= 240) {
                const int32_t adj = clamp_i32((sync - 4800) / 8, -4, 4);
                ctx->df_q2 = (int16_t)clamp_i32(ctx->df_q2 + adj, R36_MIN_AFC_Q2, R36_MAX_AFC_Q2);
            }
        }
        if (ctx->late_good_syncs < 255u) ctx->late_good_syncs++;
        if (ctx->missed_syncs) ctx->need_resync_flag = 1u;
        ctx->missed_syncs = 0u;
        ctx->scottie_have_gb = 1u;
    } else if (ctx->late_lock && ctx->env_lpf < R36_MIN_PWR_GATE_F) {
        rx_emit_partial(ctx);
        rx_reset_hunt(ctx);
        return;
    } else if (++ctx->missed_syncs >= 3u) {
        if (ctx->env_lpf < R36_MIN_PWR_GATE_F || (ctx->late_lock && ctx->late_good_syncs < 6u)) {
            if (!ctx->late_lock || ctx->late_good_syncs >= 4u) rx_emit_partial(ctx);
            rx_reset_hunt(ctx);
        } else {
            ctx->state = RX_STATE_RESYNC_LINE;
            ctx->resync_min_seq = now + 64u;
            ctx->state_start_seq = now;
            ctx->seg_stage = 0u;
            ctx->scottie_have_gb = 0u;
        }
        return;
    } else {
        ctx->scottie_have_gb = 1u;
    }

    while (next_q12 < 0) {
        next_q12 += 4096;
        ctx->anchor_seq--;
    }
    ctx->anchor_seq += (uint64_t)(next_q12 >> 12);
    ctx->anchor_frac_q12 = next_q12 & 4095;
    ctx->seg_stage = 0u;
}

static void rx_emit_pd_pair(sstv_vfp_rx_t *ctx, uint16_t width, int is_full, uint32_t flags, int is_last)
{
    if (!is_full) {
        for (uint32_t x = 0u; x < width; ++x)
            ctx->even_y[x] = (uint8_t)(((uint32_t)ctx->even_y[x] + (uint32_t)ctx->odd_y[x] + 1u) >> 1u);
        ycbcr_line_to_rgb888(ctx->even_y, ctx->odd_cb, ctx->even_cr, ctx->rgb_out, width);
        if (is_last)
            flags |= (ctx->late_lock ? SSTV_FLAG_FRAME_PARTIAL : SSTV_FLAG_FRAME_DONE);
        if (ctx->on_line) ctx->on_line(ctx->line_idx, ctx->rgb_out, flags, ctx->user);
        ctx->line_idx++;
        ctx->lines_emitted++;
    } else {
        ycbcr_line_to_rgb888(ctx->even_y, ctx->odd_cb, ctx->even_cr, ctx->rgb_out, width);
        if (ctx->on_line) ctx->on_line(ctx->line_idx, ctx->rgb_out, flags, ctx->user);
        ycbcr_line_to_rgb888(ctx->odd_y, ctx->odd_cb, ctx->even_cr, ctx->rgb_out, width);
        uint32_t f2 = flags | (is_last ? (ctx->late_lock ? SSTV_FLAG_FRAME_PARTIAL : SSTV_FLAG_FRAME_DONE) : 0u);
        if (ctx->on_line) ctx->on_line((uint16_t)(ctx->line_idx + 1u), ctx->rgb_out, f2, ctx->user);
        ctx->line_idx += 2u;
        ctx->lines_emitted += 2u;
    }
}

static void rx_process_pd(sstv_vfp_rx_t *ctx, uint64_t now)
{
    const sstv_mode_spec_t *sp = &SSTV_SPECS[ctx->mode_id];
    const int is_full = (ctx->mode_id == SSTV_MODE_PD180 || ctx->mode_id == SSTV_MODE_PD290);
    const int32_t scan = sp->scan_q12 + (ctx->line_period_q12 - sp->period_q12) / 4;
    const int32_t y0_start = ctx->anchor_frac_q12 + PD120_PORCH_Q12;
    const int32_t cr_start = y0_start + scan;
    const int32_t cb_start = cr_start + scan;
    const int32_t y1_start = cb_start + scan;

    if (ctx->seg_stage == 0u) {
        if (now < ctx->anchor_seq + (uint64_t)((y0_start + scan) >> 12) + 24u) return;
        rx_sample_planar_channel(ctx, y0_start, scan, ctx->even_y);
        ctx->seg_stage = 1u;
    }
    if (ctx->seg_stage == 1u) {
        if (now < ctx->anchor_seq + (uint64_t)((cr_start + scan) >> 12) + 24u) return;
        rx_sample_planar_channel(ctx, cr_start, scan, ctx->even_cr);
        ctx->seg_stage = 2u;
    }
    if (ctx->seg_stage == 2u) {
        if (now < ctx->anchor_seq + (uint64_t)((cb_start + scan) >> 12) + 24u) return;
        rx_sample_planar_channel(ctx, cb_start, scan, ctx->odd_cb);
        ctx->seg_stage = 3u;
    }

    const int32_t nominal = ctx->anchor_frac_q12 + ctx->line_period_q12;
    const uint64_t expected = ctx->anchor_seq + (uint64_t)(nominal >> 12);
    const int is_last = is_full ? (ctx->line_idx + 2u >= sp->height) : (ctx->line_idx >= sp->height - 1u);
    if (is_last) {
        if (now + PD120_SYNC_SAMPLES + R36_FIR_HALF + 16u >= expected) {
            rx_sample_planar_channel(ctx, y1_start, scan, ctx->odd_y);
            rx_emit_pd_pair(ctx, sp->src_pixels, is_full, SSTV_FLAG_SYNC_OK, 1);
            rx_reset_hunt(ctx);
        }
        return;
    }
    if (now < expected + 88u) return;

    const int32_t nom_period = rx_nom_period_q12(ctx, ctx->mode_id);
    const int32_t tol = nom_period / 200;
    uint64_t meas_seq = 0u;
    int32_t meas_frac = 0;
    int32_t next = nominal;
    uint32_t flags = 0u;
    if (rx_find_sync_edge_span(ctx, expected, 72, 32, &meas_seq, &meas_frac)) {
        const int32_t error = ((int32_t)(meas_seq - expected) << 12) + (meas_frac - (nominal & 4095));
        next += error / 2;
        ctx->line_period_q12 = clamp_i32(ctx->line_period_q12 + error / 16, nom_period - tol, nom_period + tol);
        if (!ctx->afc_fixed) {
            const int32_t sync = rx_mean_comp_q2(ctx, meas_seq - 240u, meas_seq - 40u);
            if (abs_i32(sync - 4800) <= 240) {
                const int32_t adj = clamp_i32((sync - 4800) / 8, -4, 4);
                ctx->df_q2 = (int16_t)clamp_i32(ctx->df_q2 + adj, R36_MIN_AFC_Q2, R36_MAX_AFC_Q2);
            }
        }
        if (ctx->late_good_syncs < 255u) ctx->late_good_syncs++;
        flags = SSTV_FLAG_SYNC_OK;
        if (ctx->missed_syncs || ctx->need_resync_flag) flags |= SSTV_FLAG_RESYNCED;
        ctx->missed_syncs = ctx->need_resync_flag = 0u;
    } else if (ctx->late_lock && ctx->env_lpf < R36_MIN_PWR_GATE_F) {
        rx_emit_partial(ctx);
        rx_reset_hunt(ctx);
        return;
    } else if (++ctx->missed_syncs >= 3u) {
        if (ctx->env_lpf < R36_MIN_PWR_GATE_F || (ctx->late_lock && ctx->late_good_syncs < 6u)) {
            if (!ctx->late_lock || ctx->late_good_syncs >= 4u) rx_emit_partial(ctx);
            rx_reset_hunt(ctx);
        } else {
            ctx->state = RX_STATE_RESYNC_LINE;
            ctx->resync_min_seq = now + 64u;
            ctx->state_start_seq = now;
            ctx->seg_stage = 0u;
        }
        return;
    }

    {
        const int32_t line_len = next - ctx->anchor_frac_q12;
        const int32_t y1_scan = sp->scan_q12 + (line_len - sp->period_q12) / 4;
        rx_sample_planar_channel(ctx, y1_start, y1_scan, ctx->odd_y);
    }
    rx_emit_pd_pair(ctx, sp->src_pixels, is_full, flags, 0);
    while (next < 0) {
        next += 4096;
        ctx->anchor_seq--;
    }
    ctx->anchor_seq += (uint64_t)(next >> 12);
    ctx->anchor_frac_q12 = next & 4095;
    ctx->seg_stage = 0u;
}

static void rx_begin_vis(sstv_vfp_rx_t *ctx, uint64_t start)
{
    ctx->vis_t0_seq = start + R36_VIS_BIT_SAMPLES;
    ctx->vis_symbol = ctx->vis_word = ctx->vis_bad = 0u;
    ctx->state = RX_STATE_VIS;
}

static void rx_process_vis(sstv_vfp_rx_t *ctx, uint64_t now)
{
    const unsigned symbol = ctx->vis_symbol;
    const uint64_t end = ctx->vis_t0_seq - R36_VIS_BIT_SAMPLES +
                         (uint64_t)symbol * R36_VIS_BIT_SAMPLES + 380u;
    if (now < end) return;
    const int32_t mean = rx_mean_comp_q2(ctx, end - 280u, end);
    if (symbol == 0u || symbol == 9u) {
        ctx->vis_bad |= (uint8_t)(mean < 4240 || mean > 5360);
    } else {
        ctx->vis_bad |= (uint8_t)(mean < 3960 || mean > 5640);
        if (mean < 4800) ctx->vis_word |= (uint8_t)(1u << (symbol - 1u));
    }
    if (++ctx->vis_symbol != 10u) return;

    unsigned parity = ctx->vis_word;
    parity ^= parity >> 4u;
    parity ^= parity >> 2u;
    parity ^= parity >> 1u;
    ctx->vis_code = (ctx->vis_bad || (parity & 1u)) ? SSTV_VIS_INVALID : (ctx->vis_word & 127u);

    const uint8_t dec_id = (ctx->vis_code < SSTV_VIS_NONE) ? sstv_mode_id_from_vis(ctx->vis_code) : SSTV_MODE_AUTO;
    if (dec_id != SSTV_MODE_AUTO && rx_mode_allowed(ctx, dec_id)) {
        ctx->mode_id = dec_id;
        ctx->state = RX_STATE_SYNC0;
    } else {
        if (ctx->on_line) ctx->on_line(0u, NULL, SSTV_FLAG_BAD_VIS, ctx->user);
        rx_reset_hunt(ctx);
    }
}

static void rx_process_sample_fsm(sstv_vfp_rx_t *ctx, uint64_t c_seq)
{
    int32_t f16_q2 = ctx->sum16 >> 4;
    int32_t f64_q2 = ctx->sum64 >> 6;
    int32_t f16_comp = f16_q2 - (int32_t)ctx->df_q2;

    switch (ctx->state) {
    case RX_STATE_HUNT_LEADER:
        if (ctx->tone_run >= R36_LEADER_MIN && ctx->env_lpf >= R36_MIN_PWR_GATE_F &&
            f16_comp >= 4200 && f16_comp < 5600) {
            uint64_t edge = c_seq;
            for (uint32_t back = 1u; back <= 24u && back < c_seq; ++back) {
                if (rx_freq_comp_at(ctx, c_seq - back) >= 6200) {
                    edge = c_seq - back + 1u;
                    break;
                }
            }
            ctx->state = RX_STATE_BREAK_OR_START;
            ctx->state_start_seq = edge;
            ctx->tone_run = 1u;
            ctx->leader_drop_cnt = 0u;
        } else if (ctx->env_lpf >= R36_MIN_PWR_GATE_F &&
                   f64_q2 >= R36_LEADER_Q2 + R36_MIN_AFC_Q2 - 40 &&
                   f64_q2 <= R36_LEADER_Q2 + R36_MAX_AFC_Q2 + 40 &&
                   abs_i32(f16_q2 - f64_q2) <= R36_LEADER_TOL_Q2 &&
                   (!ctx->tone_run || abs_i32(f64_q2 - (int32_t)ctx->leader_q2) <= R36_LEADER_TOL_Q2)) {
            if (ctx->tone_run == 0u) ctx->leader_q2 = (uint16_t)f64_q2;
            ctx->leader_drop_cnt = 0u;
            if (ctx->tone_run < R36_LEADER_SAMPLES) {
                ctx->tone_run++;
                ctx->tone_sum += f64_q2;
                if (ctx->tone_run >= R36_LEADER_MIN && !ctx->afc_fixed) {
                    ctx->df_q2 = (int16_t)clamp_i32(ctx->tone_sum / (int32_t)ctx->tone_run - R36_LEADER_Q2,
                                                    R36_MIN_AFC_Q2, R36_MAX_AFC_Q2);
                }
            }
        } else if (ctx->tone_run >= R36_LEADER_MIN && ctx->env_lpf >= R36_MIN_PWR_GATE_F &&
                   ctx->leader_drop_cnt < R36_LEADER_EDGE_HOLD) {
            ctx->leader_drop_cnt++;
        } else {
            ctx->tone_run = 0u;
            ctx->tone_sum = 0;
            if (!ctx->afc_fixed) ctx->df_q2 = 0;
            ctx->leader_drop_cnt = 0u;
        }
        if (ctx->late_lock_enabled && ctx->state == RX_STATE_HUNT_LEADER && ctx->tone_run < R36_LEADER_MIN)
            rx_hunt_sync_pulses(ctx, c_seq);
        break;

    case RX_STATE_BREAK_OR_START: {
        uint64_t elapsed = c_seq - ctx->state_start_seq;
        if (f16_comp >= 6400) {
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
            rx_begin_vis(ctx, ctx->state_start_seq);
        }
        break;
    }

    case RX_STATE_LEADER2:
        if (ctx->env_lpf >= R36_MIN_PWR_GATE_F &&
            abs_i32(f64_q2 - ctx->df_q2 - R36_LEADER_Q2) <= R36_LEADER_TOL_Q2) {
            if (ctx->tone_run == 0u) ctx->tone_sum = 0;
            ctx->leader_drop_cnt = 0u;
            ctx->tone_run++;
            if (ctx->tone_run <= 4800u) ctx->tone_sum += f64_q2;
            if (ctx->tone_run >= 800u && !ctx->afc_fixed) {
                uint32_t denom = (ctx->tone_run <= 4800u) ? ctx->tone_run : 4800u;
                int32_t mean_q2 = ctx->tone_sum / (int32_t)denom;
                ctx->df_q2 = (int16_t)clamp_i32(mean_q2 - R36_LEADER_Q2, R36_MIN_AFC_Q2, R36_MAX_AFC_Q2);
            }
        } else if (ctx->tone_run >= 800u && ctx->env_lpf >= R36_MIN_PWR_GATE_F &&
                   f16_comp >= 4200 && f16_comp < 5600) {
            uint64_t edge = c_seq;
            for (uint32_t back = 1u; back <= 24u && back < c_seq; ++back) {
                if (rx_freq_comp_at(ctx, c_seq - back) >= 6200) {
                    edge = c_seq - back + 1u;
                    break;
                }
            }
            rx_begin_vis(ctx, edge);
            ctx->tone_run = 0u;
            ctx->leader_drop_cnt = 0u;
        } else if (ctx->tone_run >= 800u && ctx->env_lpf >= R36_MIN_PWR_GATE_F &&
                   ctx->leader_drop_cnt < R36_LEADER_EDGE_HOLD) {
            ctx->leader_drop_cnt++;
        } else {
            rx_reset_hunt(ctx);
        }
        break;

    case RX_STATE_VIS:
        rx_process_vis(ctx, c_seq);
        break;

    case RX_STATE_SYNC0: {
        const uint8_t dec_id = ctx->mode_id;
        const sstv_mode_spec_t *sp = &SSTV_SPECS[dec_id];
        const uint64_t vis_end = ctx->vis_t0_seq + 9u * R36_VIS_BIT_SAMPLES;
        if (dec_id == SSTV_MODE_SCOTTIE_S1 || dec_id == SSTV_MODE_SCOTTIE_S2) {
            if (c_seq >= vis_end + 80u) {
                const int32_t post = rx_mean_comp_q2(ctx, vis_end + 12u, vis_end + 68u);
                if (post < 5400) {
                    const uint64_t nom_sync0 = vis_end + sp->sync_samples;
                    if (c_seq >= nom_sync0 + 88u) {
                        uint64_t s0 = nom_sync0;
                        int32_t f0 = 0;
                        rx_find_sync_edge_span(ctx, nom_sync0, 72, 22, &s0, &f0);
                        rx_start_frame(ctx, s0, f0, dec_id, 0u);
                    }
                } else {
                    uint64_t s0 = vis_end;
                    int32_t f0 = 0;
                    rx_find_sync_edge_span(ctx, vis_end, 48, 22, &s0, &f0);
                    rx_start_frame(ctx, s0, f0, dec_id, 0u);
                }
            }
            break;
        }
        {
            const uint64_t nom_sync0 = vis_end + sp->sync_samples;
            if (c_seq >= nom_sync0 + 88u) {
                uint64_t s0 = nom_sync0;
                int32_t f0 = 0;
                if (sp->sync_kind == SYNC_KIND_MARTIN)
                    rx_find_martin_sync(ctx, nom_sync0, 64, &s0);
                else
                    rx_find_sync_edge_span(ctx, nom_sync0, 72, rx_porch_span_for_mode(dec_id), &s0, &f0);
                rx_start_frame(ctx, s0, f0, dec_id, 0u);
            }
        }
        break;
    }

    case RX_STATE_DECODE:
        if (ctx->mode_id == SSTV_MODE_MARTIN_M1 || ctx->mode_id == SSTV_MODE_MARTIN_M2) {
            rx_process_martin(ctx, c_seq);
        } else if (ctx->mode_id == SSTV_MODE_SCOTTIE_S1 || ctx->mode_id == SSTV_MODE_SCOTTIE_S2) {
            rx_process_scottie(ctx, c_seq);
        } else if (ctx->mode_id >= SSTV_MODE_PD120) {
            rx_process_pd(ctx, c_seq);
        } else if (ctx->line_idx == (SSTV_IMG_H_R36 - 1u)) {
            int32_t end_q12 = ctx->anchor_frac_q12 + ctx->line_period_q12;
            uint64_t exp_end = ctx->anchor_seq + (uint64_t)(end_q12 >> 12);
            int32_t exp_frac = end_q12 & 4095;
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
                    while (next_q12 < 0) { next_q12 += 4096; next_seq--; }
                    while (next_q12 >= 4096) { next_q12 -= 4096; next_seq++; }
                    const int32_t nom_period = rx_nom_period_q12(ctx, SSTV_MODE_ROBOT36);
                    ctx->line_period_q12 = clamp_i32(ctx->line_period_q12 + (err_q12 >> 4),
                                                     nom_period - 49152, nom_period + 49152);
                    if (!ctx->afc_fixed) {
                        int32_t sync_f = rx_mean_comp_q2(ctx, meas_seq - 112u, meas_seq - 32u);
                        if (sync_f >= 4560 && sync_f <= 5040) {
                            ctx->df_q2 = (int16_t)clamp_i32(
                                (int32_t)ctx->df_q2 + clamp_i32((sync_f - 4800) >> 3, -4, 4),
                                R36_MIN_AFC_Q2, R36_MAX_AFC_Q2);
                        }
                    }
                    if (ctx->late_good_syncs < 255u) ctx->late_good_syncs++;
                    ctx->missed_syncs = 0u;
                    rx_decode_scanline(ctx, next_seq, next_q12, 1u);
                    if (ctx->state == RX_STATE_DECODE) {
                        ctx->anchor_seq = next_seq;
                        ctx->anchor_frac_q12 = next_q12;
                    }
                }
            } else if (c_seq >= exp_seq + 528u) {
                uint64_t meas_seq = 0u;
                int32_t meas_frac = 0;
                if (rx_find_sync_edge(ctx, exp_seq, 480, &meas_seq, &meas_frac)) {
                    ctx->need_resync_flag = 1u;
                    ctx->missed_syncs = 0u;
                    if (ctx->late_good_syncs < 255u) ctx->late_good_syncs++;
                    rx_decode_scanline(ctx, meas_seq, meas_frac, 1u);
                    if (ctx->state == RX_STATE_DECODE) {
                        ctx->anchor_seq = meas_seq;
                        ctx->anchor_frac_q12 = meas_frac;
                    }
                } else if (ctx->late_lock && ctx->env_lpf < R36_MIN_PWR_GATE_F) {
                    rx_decode_scanline(ctx, exp_seq, exp_frac, 0u);
                    if (ctx->late_good_syncs >= 4u) rx_emit_partial(ctx);
                    rx_reset_hunt(ctx);
                } else {
                    ctx->missed_syncs++;
                    if (ctx->missed_syncs >= 3u) {
                        if (ctx->env_lpf < R36_MIN_PWR_GATE_F || (ctx->late_lock && ctx->late_good_syncs < 6u)) {
                            if (!ctx->late_lock || ctx->late_good_syncs >= 4u) rx_emit_partial(ctx);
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
            const uint8_t dec_id = ctx->mode_id;
            const sstv_mode_spec_t *sp = &SSTV_SPECS[dec_id];
            uint64_t cand_seq = c_seq - 48u;
            uint64_t meas_seq = 0u;
            int32_t meas_frac = 0;
            const int found = (sp->sync_kind == SYNC_KIND_MARTIN)
                ? rx_find_martin_sync(ctx, cand_seq, 0, &meas_seq)
                : rx_find_sync_edge_span(ctx, cand_seq, 0, rx_porch_span_for_mode(dec_id), &meas_seq, &meas_frac);
            if (found) {
                ctx->anchor_seq = meas_seq;
                ctx->anchor_frac_q12 = meas_frac;
                ctx->missed_syncs = 0u;
                ctx->need_resync_flag = 1u;
                ctx->align_sep_parity = (dec_id == SSTV_MODE_ROBOT36) ? 1u : 0u;
                ctx->seg_stage = 0u;
                ctx->state = RX_STATE_DECODE;
            } else {
                const uint32_t resync_limit = ctx->late_lock ? 16000u : 38400u;
                if ((c_seq - ctx->state_start_seq) >= resync_limit) {
                    if (!ctx->late_lock || ctx->late_good_syncs >= 4u) rx_emit_partial(ctx);
                    rx_reset_hunt(ctx);
                }
            }
        }
        break;

    default:
        rx_reset_hunt(ctx);
        break;
    }
}

/* ---- Public RX API ---- */

void sstv_dsp_rx_init(sstv_vfp_rx_t *ctx, sstv_line_cb_t on_line, void *user)
{
    if (!ctx) return;
    zero_bytes(ctx, sizeof(*ctx));
    ctx->on_line = on_line;
    ctx->user = user;
    ctx->vis_code = SSTV_VIS_NONE;
    ctx->mode_filter = SSTV_MODE_AUTO;
    ctx->line_period_q12 = R36_LINE_PERIOD_NOM;
}

void sstv_dsp_rx_set_mode_filter(sstv_vfp_rx_t *ctx, uint8_t filter_mode)
{
    if (!ctx) return;
    if (filter_mode >= SSTV_MODE_COUNT) filter_mode = SSTV_MODE_AUTO;
    if (ctx->mode_filter == filter_mode) return;
    ctx->mode_filter = filter_mode;
    if (filter_mode != SSTV_MODE_AUTO &&
        (ctx->state == RX_STATE_DECODE || ctx->state == RX_STATE_RESYNC_LINE || ctx->state == RX_STATE_SYNC0) &&
        ctx->mode_id != filter_mode) {
        if (ctx->state == RX_STATE_DECODE || ctx->state == RX_STATE_RESYNC_LINE)
            rx_emit_partial(ctx);
        rx_reset_hunt(ctx);
    } else if (ctx->state == RX_STATE_HUNT_LEADER) {
        zero_bytes(ctx->hunt, sizeof(ctx->hunt));
        ctx->hunt_pulse_last_seq = 0u;
    }
}

void sstv_dsp_rx_set_late_lock(sstv_vfp_rx_t *ctx, uint8_t enabled)
{
    if (!ctx) return;
    ctx->late_lock_enabled = enabled ? 1u : 0u;
    if (!ctx->late_lock_enabled) {
        zero_bytes(ctx->hunt, sizeof(ctx->hunt));
        ctx->hunt_pulse_last_seq = 0u;
    }
}

void sstv_dsp_rx_set_afc(sstv_vfp_rx_t *ctx, uint8_t fixed, int16_t offset_hz)
{
    if (!ctx) return;
    const int32_t q2 = clamp_i32((int32_t)offset_hz * 4, R36_MIN_AFC_Q2, R36_MAX_AFC_Q2);
    ctx->afc_fixed = fixed ? 1u : 0u;
    ctx->afc_manual_q2 = (int16_t)q2;
    if (ctx->afc_fixed) ctx->df_q2 = ctx->afc_manual_q2;
    else if (ctx->state == RX_STATE_HUNT_LEADER && ctx->tone_run < R36_LEADER_MIN) ctx->df_q2 = 0;
}

void sstv_dsp_rx_set_slant(sstv_vfp_rx_t *ctx, int16_t ppm)
{
    if (!ctx) return;
    ctx->slant_ppm = (int16_t)clamp_i32((int32_t)ppm, -5000, 5000);
    if (ctx->state == RX_STATE_DECODE || ctx->state == RX_STATE_RESYNC_LINE || ctx->state == RX_STATE_SYNC0)
        ctx->line_period_q12 = rx_nom_period_q12(ctx, ctx->mode_id);
    else
        ctx->line_period_q12 = rx_nom_period_q12(ctx, ctx->mode_filter);
}

void sstv_dsp_rx_reset(sstv_vfp_rx_t *ctx)
{
    if (!ctx) return;
    rx_reset_fir(ctx);
    rx_reset_hunt(ctx);
    ctx->seq_valid = 0u;
    ctx->vis_code = SSTV_VIS_NONE;
}

int16_t sstv_dsp_rx_df_hz(const sstv_vfp_rx_t *ctx)
{
    return ctx ? (int16_t)(ctx->df_q2 / 4) : 0;
}

void sstv_dsp_rx_flush(sstv_vfp_rx_t *ctx)
{
    if (!ctx) return;
    if (ctx->state == RX_STATE_DECODE || ctx->state == RX_STATE_RESYNC_LINE) {
        const uint8_t mid = ctx->mode_id;
        if (mid == SSTV_MODE_MARTIN_M1 || mid == SSTV_MODE_MARTIN_M2) {
            if (ctx->state == RX_STATE_DECODE && ctx->line_idx == SSTV_SPECS[mid].height - 1u)
                rx_process_martin(ctx, ctx->ring_head_seq);
            if (ctx->state == RX_STATE_HUNT_LEADER) return;
        } else if (mid == SSTV_MODE_PD120) {
            if (ctx->state == RX_STATE_DECODE && ctx->mode_id >= SSTV_MODE_PD120 &&
                (ctx->line_idx + ((ctx->mode_id == SSTV_MODE_PD120) ? 1u : 2u)) >= SSTV_SPECS[ctx->mode_id].height)
                rx_process_pd(ctx, ctx->ring_head_seq);
            if (ctx->state == RX_STATE_HUNT_LEADER) return;
        } else if (mid == SSTV_MODE_SCOTTIE_S1 || mid == SSTV_MODE_SCOTTIE_S2) {
            if (ctx->state == RX_STATE_DECODE &&
                ctx->line_idx == SSTV_SPECS[mid].height - 1u &&
                ctx->seg_stage == 0u && ctx->scottie_have_gb) {
                rx_process_scottie(ctx, ctx->ring_head_seq + R36_FIR_HALF + 28u);
            }
            if (ctx->state == RX_STATE_HUNT_LEADER) return;
        } else if (ctx->line_idx == (SSTV_IMG_H_R36 - 1u)) {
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

int sstv_dsp_rx_feed(sstv_vfp_rx_t *ctx, const int16_t *pcm16, size_t n_samples, uint64_t sample_seq)
{
    if (!ctx) return -1;
    if (n_samples == 0u) {
        sstv_dsp_rx_flush(ctx);
        return 0;
    }
    if (!pcm16) return -1;

    if (ctx->seq_valid && sample_seq != ctx->expected_seq) {
        rx_reset_fir(ctx);
        if (sample_seq < ctx->expected_seq) {
            if (ctx->state == RX_STATE_DECODE || ctx->state == RX_STATE_RESYNC_LINE)
                rx_emit_partial(ctx);
            rx_reset_hunt(ctx);
        } else {
            uint64_t gap = sample_seq - ctx->expected_seq;
            if (ctx->state == RX_STATE_DECODE || ctx->state == RX_STATE_RESYNC_LINE) {
                if (gap >= R36_MAX_RECOVER_GAP) {
                    rx_emit_partial(ctx);
                    rx_reset_hunt(ctx);
                } else {
                    const sstv_mode_spec_t *sp = &SSTV_SPECS[ctx->mode_id];
                    const uint32_t period = (uint32_t)(sp->period_q12 >> 12);
                    const uint32_t height = sp->height;
                    const uint16_t approx_lines = (uint16_t)(((uint32_t)gap + period / 2u) / period);
                    if (ctx->mode_id == SSTV_MODE_ROBOT36 && ctx->have_even && ctx->on_line && ctx->line_idx > 0u) {
                        const uint8_t *cb = ctx->have_last_cb ? ctx->last_cb : NULL;
                        if (!cb) {
                            fill_u8(ctx->odd_cb, 128u, SSTV_IMG_W);
                            cb = ctx->odd_cb;
                        }
                        ycbcr_line_to_rgb888(ctx->even_y, cb, ctx->even_cr, ctx->rgb_out, SSTV_IMG_W);
                        ctx->lines_emitted++;
                        ctx->on_line((uint16_t)(ctx->line_idx - 1u), ctx->rgb_out,
                                     SSTV_FLAG_SYNC_OK | SSTV_FLAG_RESYNCED, ctx->user);
                        ctx->have_even = 0u;
                    }
                    if ((uint32_t)ctx->line_idx + (uint32_t)approx_lines >= height) {
                        rx_emit_partial(ctx);
                        rx_reset_hunt(ctx);
                    } else {
                        ctx->line_idx = (uint16_t)(ctx->line_idx + approx_lines);
                        ctx->need_resync_flag = 1u;
                        ctx->align_sep_parity = (ctx->mode_id == SSTV_MODE_ROBOT36) ? 1u : 0u;
                        ctx->seg_stage = 0u;
                        ctx->scottie_have_gb = 0u;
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

    /* VFP single-precision analytic FIR + conjugate-product discriminator */
    float hist[SSTV_FIR_RING];
    for (unsigned i = 0u; i < SSTV_FIR_RING; ++i)
        hist[i] = ctx->fir_hist[i];
    uint8_t fir_valid = ctx->fir_valid;
    uint8_t fir_pos = ctx->fir_pos;
    float prev_i = ctx->prev_i;
    float prev_q = ctx->prev_q;
    float env_lpf = ctx->env_lpf;
    const float rad_to_q2hz = 64000.0f / 6.283185307179586f;

    for (size_t i = 0u; i < n_samples; ++i) {
        hist[fir_pos] = (float)pcm16[i];
        fir_pos = (uint8_t)((fir_pos + 1u) & R36_FIR_MASK);
        if (fir_valid < SSTV_FIR_RING - 1u)
            fir_valid++;

        if (fir_valid == SSTV_FIR_RING - 1u) {
            uint8_t c_pos = (uint8_t)((fir_pos - SSTV_FIR_RING / 2u) & R36_FIR_MASK);
            float acc_i = R36_H_I_F[0] * hist[c_pos];
            float acc_q = 0.0f;
            for (uint32_t k = 1u; k <= R36_FIR_HALF; ++k) {
                float older = hist[(c_pos - k) & R36_FIR_MASK];
                float newer = hist[(c_pos + k) & R36_FIR_MASK];
                acc_i += R36_H_I_F[k] * (older + newer);
                acc_q += R36_H_Q_F[k - 1u] * (older - newer);
            }

            float pwr = (acc_i * acc_i + acc_q * acc_q) * (1.0f / 4096.0f);
            if (pwr > R36_PWR_MAX_F) pwr = R36_PWR_MAX_F;
            env_lpf = env_lpf * (31.0f / 32.0f) + pwr;
            ctx->env_lpf = env_lpf;

            float d_i = acc_i * prev_i + acc_q * prev_q;
            float d_q = acc_q * prev_i - acc_i * prev_q;
            float ang = vfp_fast_atan2f(d_q, d_i);
            float fq2 = ang * rad_to_q2hz;
            int32_t freq_q2 = (int32_t)(fq2 + (fq2 >= 0.0f ? 0.5f : -0.5f));

            uint64_t c_seq = ctx->ring_head_seq;
            uint32_t widx = (uint32_t)c_seq & (SSTV_HIST_LEN - 1u);
            ctx->sum16 += freq_q2 - (int32_t)ctx->freq_ring[(widx - 16u) & (SSTV_HIST_LEN - 1u)];
            ctx->sum64 += freq_q2 - (int32_t)ctx->freq_ring[(widx - 64u) & (SSTV_HIST_LEN - 1u)];
            ctx->freq_ring[widx] = (int16_t)freq_q2;
            ctx->ring_head_seq = c_seq + 1u;

            rx_process_sample_fsm(ctx, c_seq);

            prev_i = acc_i;
            prev_q = acc_q;
        }
    }

    for (unsigned i = 0u; i < SSTV_FIR_RING; ++i)
        ctx->fir_hist[i] = hist[i];
    ctx->fir_valid = fir_valid;
    ctx->fir_pos = fir_pos;
    ctx->prev_i = prev_i;
    ctx->prev_q = prev_q;
    ctx->expected_seq = sample_seq + (uint64_t)n_samples;

    return (ctx->state == RX_STATE_DECODE || ctx->state == RX_STATE_RESYNC_LINE) ? 1 : 0;
}

/* ---- VFP-Accelerated Multi-Mode TX Synthesizer ---- */

static uint32_t tx_hz_to_inc(uint32_t f_hz)
{
    return f_hz * 268435u + (f_hz * 57u + 62u) / 125u;
}

static uint32_t tx_val_to_inc(uint8_t val)
{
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
    return (int16_t)((q >= 2u) ? -v : v);
}

static uint32_t tx_vis_tone_hz(uint8_t vis_code, uint8_t step)
{
    if (step == 0u || step == 9u) return 1200u;
    if (step == 8u) {
        uint32_t ones = 0u;
        for (uint8_t b = 0u; b < 7u; ++b)
            ones += (vis_code >> b) & 1u;
        return (ones & 1u) ? 1100u : 1300u;
    }
    return (((unsigned)vis_code >> (step - 1u)) & 1u) ? 1100u : 1300u;
}

static void rgb888_row_to_ycbcr(const uint8_t *rgb, uint8_t *y_out, uint8_t *cb_out, uint8_t *cr_out, uint16_t width)
{
    for (size_t x = 0u; x < width; ++x) {
        float r = (float)rgb[x * 3u + 0u];
        float g = (float)rgb[x * 3u + 1u];
        float b = (float)rgb[x * 3u + 2u];
        y_out[x]  = clamp_u8((int32_t)(0.299000f * r + 0.587000f * g + 0.114000f * b + 0.5f));
        cb_out[x] = clamp_u8((int32_t)(128.0f - 0.168736f * r - 0.331264f * g + 0.500000f * b + 0.5f));
        cr_out[x] = clamp_u8((int32_t)(128.0f + 0.500000f * r - 0.418688f * g - 0.081312f * b + 0.5f));
    }
}

static int tx_load_pair(sstv_vfp_tx_t *ctx, uint16_t even_line)
{
    if (!ctx->fetch_row) return -1;
    uint16_t w = ctx->width ? ctx->width : SSTV_IMG_W;
    if (ctx->fetch_row(even_line, ctx->row_tmp, ctx->user) != 0) return -1;
    rgb888_row_to_ycbcr(ctx->row_tmp, ctx->y_even, ctx->cb, ctx->cr, w);
    if (ctx->fetch_row((uint16_t)(even_line + 1u), ctx->row_tmp, ctx->user) != 0) return -1;
    rgb888_row_to_ycbcr(ctx->row_tmp, ctx->y_odd, ctx->cb1, ctx->cr1, w);
    for (size_t x = 0u; x < w; ++x) {
        ctx->cb[x] = (uint8_t)(((uint32_t)ctx->cb[x] + (uint32_t)ctx->cb1[x] + 1u) >> 1u);
        ctx->cr[x] = (uint8_t)(((uint32_t)ctx->cr[x] + (uint32_t)ctx->cr1[x] + 1u) >> 1u);
    }
    ctx->pair_loaded = 1u;
    return 0;
}

static void tx_set_tone(sstv_vfp_tx_t *ctx, uint32_t samples, uint32_t hz)
{
    ctx->seg_len = samples;
    ctx->phase_inc = tx_hz_to_inc(hz);
    ctx->scan_stride = 0u;
    ctx->scan_ptr = NULL;
}

static void tx_set_tone_q12(sstv_vfp_tx_t *ctx, uint32_t dur_q12, uint32_t hz)
{
    const uint32_t total = ctx->seg_frac_q12 + dur_q12;
    uint32_t n = total >> 12u;
    if (n == 0u) n = 1u;
    ctx->seg_frac_q12 = total & 4095u;
    tx_set_tone(ctx, n, hz);
}

static void tx_set_scan_q12(sstv_vfp_tx_t *ctx, uint32_t dur_q12, const uint8_t *ptr, uint8_t stride)
{
    const uint32_t total = ctx->seg_frac_q12 + dur_q12;
    uint32_t n = total >> 12u;
    if (n == 0u) n = 1u;
    ctx->seg_frac_q12 = total & 4095u;
    ctx->seg_len = n;
    ctx->scan_ptr = ptr;
    ctx->scan_stride = stride;
}

static int tx_abort(sstv_vfp_tx_t *ctx)
{
    ctx->aborted = 1u;
    ctx->stage = TX_STAGE_DONE;
    ctx->seg_len = 0u;
    ctx->scan_stride = 0u;
    ctx->scan_ptr = NULL;
    return -1;
}

static int tx_load_line_data(sstv_vfp_tx_t *ctx, uint16_t line_idx)
{
    if (!ctx->fetch_row) return tx_abort(ctx);
    if (ctx->mode_id == SSTV_MODE_ROBOT36) {
        if ((line_idx & 1u) == 0u && tx_load_pair(ctx, line_idx) != 0)
            return tx_abort(ctx);
        return 0;
    }
    if (ctx->mode_id == SSTV_MODE_PD180 || ctx->mode_id == SSTV_MODE_PD290) {
        if (tx_load_pair(ctx, line_idx) != 0)
            return tx_abort(ctx);
        return 0;
    }
    if (ctx->fetch_row(line_idx, ctx->row_tmp, ctx->user) != 0)
        return tx_abort(ctx);
    if (ctx->mode_id == SSTV_MODE_PD120)
        rgb888_row_to_ycbcr(ctx->row_tmp, ctx->y_even, ctx->cb, ctx->cr, ctx->width);
    return 0;
}

static void tx_enter_line(sstv_vfp_tx_t *ctx)
{
    const uint8_t mid = ctx->mode_id;
    if (ctx->line_idx >= ctx->height) {
        ctx->stage = TX_STAGE_DONE;
        ctx->seg_len = 0u;
        ctx->scan_stride = 0u;
        ctx->scan_ptr = NULL;
        return;
    }
    if (tx_load_line_data(ctx, ctx->line_idx) != 0) return;
    if (mid == SSTV_MODE_ROBOT36) {
        ctx->stage = TX_STAGE_LINE_SYNC;
        tx_set_tone(ctx, R36_SYNC_SAMPLES, 1200u);
    } else if (mid == SSTV_MODE_MARTIN_M1 || mid == SSTV_MODE_MARTIN_M2) {
        ctx->stage = TX_STAGE_LINE_SYNC;
        tx_set_tone_q12(ctx, M_SYNC_Q12, 1200u);
    } else if (mid == SSTV_MODE_SCOTTIE_S1 || mid == SSTV_MODE_SCOTTIE_S2) {
        if (ctx->line_idx == 0u) {
            ctx->stage = TX_STAGE_SC_INIT_SYNC;
            tx_set_tone_q12(ctx, S_SYNC_Q12, 1200u);
        } else {
            ctx->stage = TX_STAGE_LINE_PORCH;
            ctx->ch_idx = 1u;
            tx_set_tone_q12(ctx, S_PORCH_Q12, 1500u);
        }
    } else {
        ctx->stage = TX_STAGE_LINE_SYNC;
        tx_set_tone_q12(ctx, PD120_SYNC_Q12, 1200u);
    }
}

static void tx_advance_stage(sstv_vfp_tx_t *ctx)
{
    const sstv_mode_spec_t *sp = &SSTV_SPECS[ctx->mode_id];
    const uint8_t mid = ctx->mode_id;
    ctx->seg_pos = 0u;

    switch (ctx->stage) {
    case TX_STAGE_LEADER1:
        ctx->stage = TX_STAGE_BREAK;
        tx_set_tone(ctx, R36_BREAK_SAMPLES, 1200u);
        break;
    case TX_STAGE_BREAK:
        ctx->stage = TX_STAGE_LEADER2;
        tx_set_tone(ctx, R36_LEADER_SAMPLES, 1900u);
        break;
    case TX_STAGE_LEADER2:
        ctx->stage = TX_STAGE_VIS;
        ctx->vis_step = 0u;
        tx_set_tone(ctx, R36_VIS_BIT_SAMPLES, tx_vis_tone_hz(ctx->vis_code, 0u));
        break;
    case TX_STAGE_VIS:
        ctx->vis_step++;
        if (ctx->vis_step < 10u) {
            tx_set_tone(ctx, R36_VIS_BIT_SAMPLES, tx_vis_tone_hz(ctx->vis_code, ctx->vis_step));
        } else {
            ctx->line_idx = 0u;
            ctx->pair_loaded = 0u;
            ctx->seg_frac_q12 = 0u;
            tx_enter_line(ctx);
        }
        break;
    case TX_STAGE_SC_INIT_SYNC:
        ctx->stage = TX_STAGE_LINE_PORCH;
        ctx->ch_idx = 1u;
        tx_set_tone_q12(ctx, S_PORCH_Q12, 1500u);
        break;
    case TX_STAGE_LINE_SYNC:
        if (mid == SSTV_MODE_ROBOT36) {
            ctx->stage = TX_STAGE_LINE_PORCH;
            tx_set_tone(ctx, R36_PORCH_SAMPLES, 1500u);
        } else if (mid == SSTV_MODE_MARTIN_M1 || mid == SSTV_MODE_MARTIN_M2) {
            ctx->stage = TX_STAGE_LINE_PORCH;
            ctx->ch_idx = 1u;
            tx_set_tone_q12(ctx, M_PORCH_Q12, 1500u);
        } else if (mid == SSTV_MODE_SCOTTIE_S1 || mid == SSTV_MODE_SCOTTIE_S2) {
            ctx->stage = TX_STAGE_LINE_CPORCH;
            ctx->ch_idx = 0u;
            tx_set_tone_q12(ctx, S_PORCH_Q12, 1500u);
        } else {
            ctx->stage = TX_STAGE_LINE_PORCH;
            tx_set_tone_q12(ctx, PD120_PORCH_Q12, 1500u);
        }
        break;
    case TX_STAGE_LINE_PORCH:
        if (mid == SSTV_MODE_ROBOT36) {
            ctx->stage = TX_STAGE_LINE_Y;
            ctx->seg_len = R36_Y_SAMPLES;
            ctx->scan_ptr = (ctx->line_idx & 1u) ? ctx->y_odd : ctx->y_even;
            ctx->scan_stride = 1u;
        } else if (mid >= SSTV_MODE_PD120) {
            ctx->stage = TX_STAGE_PD_Y0;
            tx_set_scan_q12(ctx, (uint32_t)sp->scan_q12, ctx->y_even, 1u);
        } else {
            ctx->stage = TX_STAGE_LINE_RGB;
            tx_set_scan_q12(ctx, (uint32_t)sp->scan_q12, ctx->row_tmp + ctx->ch_idx, 3u);
        }
        break;
    case TX_STAGE_LINE_Y:
        ctx->stage = TX_STAGE_LINE_SEP;
        tx_set_tone(ctx, R36_SEP_SAMPLES, (ctx->line_idx & 1u) ? 2300u : 1500u);
        break;
    case TX_STAGE_LINE_SEP:
        if (mid == SSTV_MODE_ROBOT36) {
            ctx->stage = TX_STAGE_LINE_CPORCH;
            tx_set_tone(ctx, R36_CPORCH_SAMPLES, 1900u);
        } else if (mid == SSTV_MODE_MARTIN_M1 || mid == SSTV_MODE_MARTIN_M2) {
            if (ctx->ch_idx == 3u) {
                ctx->line_idx++;
                tx_enter_line(ctx);
            } else {
                ctx->stage = TX_STAGE_LINE_RGB;
                tx_set_scan_q12(ctx, (uint32_t)sp->scan_q12, ctx->row_tmp + ctx->ch_idx, 3u);
            }
        } else {
            ctx->stage = TX_STAGE_LINE_RGB;
            tx_set_scan_q12(ctx, (uint32_t)sp->scan_q12, ctx->row_tmp + ctx->ch_idx, 3u);
        }
        break;
    case TX_STAGE_LINE_CPORCH:
        if (mid == SSTV_MODE_ROBOT36) {
            ctx->stage = TX_STAGE_LINE_CHROMA;
            ctx->seg_len = R36_CHROMA_SAMPLES;
            ctx->scan_ptr = (ctx->line_idx & 1u) ? ctx->cb : ctx->cr;
            ctx->scan_stride = 1u;
        } else {
            ctx->stage = TX_STAGE_LINE_RGB;
            tx_set_scan_q12(ctx, (uint32_t)sp->scan_q12, ctx->row_tmp, 3u);
        }
        break;
    case TX_STAGE_LINE_CHROMA:
        ctx->line_idx++;
        tx_enter_line(ctx);
        break;
    case TX_STAGE_LINE_RGB:
        if (mid == SSTV_MODE_MARTIN_M1 || mid == SSTV_MODE_MARTIN_M2) {
            ctx->ch_idx = (ctx->ch_idx == 1u) ? 2u : (ctx->ch_idx == 2u) ? 0u : 3u;
            ctx->stage = TX_STAGE_LINE_SEP;
            tx_set_tone_q12(ctx, M_PORCH_Q12, 1500u);
        } else {
            if (ctx->ch_idx == 1u) {
                ctx->ch_idx = 2u;
                ctx->stage = TX_STAGE_LINE_SEP;
                tx_set_tone_q12(ctx, S_PORCH_Q12, 1500u);
            } else if (ctx->ch_idx == 2u) {
                ctx->stage = TX_STAGE_LINE_SYNC;
                tx_set_tone_q12(ctx, S_SYNC_Q12, 1200u);
            } else {
                ctx->line_idx++;
                tx_enter_line(ctx);
            }
        }
        break;
    case TX_STAGE_PD_Y0:
        ctx->stage = TX_STAGE_PD_CR;
        tx_set_scan_q12(ctx, (uint32_t)sp->scan_q12, ctx->cr, 1u);
        break;
    case TX_STAGE_PD_CR:
        ctx->stage = TX_STAGE_PD_CB;
        tx_set_scan_q12(ctx, (uint32_t)sp->scan_q12, ctx->cb, 1u);
        break;
    case TX_STAGE_PD_CB:
        ctx->stage = TX_STAGE_PD_Y1;
        tx_set_scan_q12(ctx, (uint32_t)sp->scan_q12,
                        (mid == SSTV_MODE_PD180 || mid == SSTV_MODE_PD290) ? ctx->y_odd : ctx->y_even, 1u);
        break;
    case TX_STAGE_PD_Y1:
        ctx->line_idx += (mid == SSTV_MODE_PD180 || mid == SSTV_MODE_PD290) ? 2u : 1u;
        tx_enter_line(ctx);
        break;
    default:
        ctx->stage = TX_STAGE_DONE;
        ctx->seg_len = 0u;
        ctx->scan_stride = 0u;
        ctx->scan_ptr = NULL;
        break;
    }
}

void sstv_dsp_tx_init(sstv_vfp_tx_t *ctx, uint8_t mode_id, sstv_row_cb_t fetch_row, void *user)
{
    if (!ctx) return;
    if (mode_id < SSTV_MODE_ROBOT36 || mode_id >= SSTV_MODE_COUNT)
        mode_id = SSTV_MODE_ROBOT36;
    zero_bytes(ctx, sizeof(*ctx));
    ctx->fetch_row = fetch_row;
    ctx->user = user;
    ctx->mode_id = mode_id;
    ctx->vis_code = SSTV_SPECS[mode_id].vis_code;
    ctx->width = sstv_mode_width_from_id(mode_id);
    ctx->height = SSTV_SPECS[mode_id].height;
    ctx->stage = TX_STAGE_LEADER1;
    tx_set_tone(ctx, R36_LEADER_SAMPLES, 1900u);
}

uint32_t sstv_mode_tx_lease_ms(uint8_t mode_id)
{
    switch (mode_id) {
    case SSTV_MODE_ROBOT36:    return 43000u;
    case SSTV_MODE_MARTIN_M1:  return 124000u;
    case SSTV_MODE_MARTIN_M2:  return 66000u;
    case SSTV_MODE_SCOTTIE_S1: return 120000u;
    case SSTV_MODE_SCOTTIE_S2: return 80000u;
    case SSTV_MODE_PD120:      return 136000u;
    case SSTV_MODE_PD180:      return 195000u;
    case SSTV_MODE_PD290:      return 300000u;
    default:                   return 43000u;
    }
}

size_t sstv_dsp_tx_pull(sstv_vfp_tx_t *ctx, int16_t *pcm16_out, size_t max_samples)
{
    size_t produced = 0u;
    if (!ctx || !pcm16_out || max_samples == 0u || ctx->aborted || ctx->stage == TX_STAGE_DONE)
        return 0u;

    while (produced < max_samples && ctx->stage != TX_STAGE_DONE) {
        uint32_t inc = ctx->phase_inc;
        if (ctx->scan_stride) {
            const uint32_t pw = ctx->width ? ctx->width : SSTV_SPECS[ctx->mode_id].src_pixels;
            const uint32_t col = (ctx->seg_pos * pw) / ctx->seg_len;
            inc = tx_val_to_inc(ctx->scan_ptr[col * ctx->scan_stride]);
        }
        int16_t samp = tx_sin_q15(ctx->phase);
        /* VFP raised-cosine fade-in on Leader 1 start to prevent SSB key clicks */
        if (ctx->stage == TX_STAGE_LEADER1 && ctx->seg_pos < 32u) {
            float env = 0.5f * (1.0f - vfp_cosf(3.14159265f * (float)(ctx->seg_pos + 1u) * (1.0f / 32.0f)));
            samp = (int16_t)((float)samp * env);
        }
        pcm16_out[produced++] = samp;
        ctx->phase += inc;
        ctx->sample_total++;
        ctx->seg_pos++;
        if (ctx->seg_pos >= ctx->seg_len)
            tx_advance_stage(ctx);
    }
    return produced;
}

/* ---- RGB565 <-> RGB888 Converters ---- */

void sstv_dsp_rgb888_to_rgb565(const uint8_t *rgb888, uint16_t *rgb565_out, size_t n_pixels)
{
    if (!rgb888 || !rgb565_out) return;
    if (K && K->gfx.rgb888_to_rgb565) {
        K->gfx.rgb888_to_rgb565(rgb888, rgb565_out, (uint32_t)n_pixels);
        return;
    }
    for (size_t i = 0u; i < n_pixels; ++i) {
        uint16_t r = (uint16_t)(rgb888[i * 3u + 0u] >> 3u);
        uint16_t g = (uint16_t)(rgb888[i * 3u + 1u] >> 2u);
        uint16_t b = (uint16_t)(rgb888[i * 3u + 2u] >> 3u);
        rgb565_out[i] = (uint16_t)((r << 11u) | (g << 5u) | b);
    }
}

void sstv_dsp_rgb565_to_rgb888(const uint16_t *rgb565, uint8_t *rgb888_out, size_t n_pixels)
{
    if (!rgb565 || !rgb888_out) return;
    for (size_t i = 0u; i < n_pixels; ++i) {
        uint16_t p = rgb565[i];
        uint32_t r5 = (uint32_t)((p >> 11u) & 0x1Fu);
        uint32_t g6 = (uint32_t)((p >> 5u) & 0x3Fu);
        uint32_t b5 = (uint32_t)(p & 0x1Fu);
        rgb888_out[i * 3u + 0u] = (uint8_t)((r5 << 3u) | (r5 >> 2u));
        rgb888_out[i * 3u + 1u] = (uint8_t)((g6 << 2u) | (g6 >> 4u));
        rgb888_out[i * 3u + 2u] = (uint8_t)((b5 << 3u) | (b5 >> 2u));
    }
}

/* ---- V1.1 512-pt Host DSP FFT Tuning Scope (900..2600 Hz @ 16 kHz) ---- */

void sstv_scope_init(struct sstv_scope *sc, void *work, size_t work_bytes)
{
    if (!sc) return;
    zero_bytes(sc, sizeof(*sc));
    const float two_pi = 6.28318530717958647692f;
    for (unsigned i = 0u; i < SSTV_FFT_N; ++i) {
        float c = (K && K->dsp.fast_cosf)
                ? K->dsp.fast_cosf(two_pi * (float)i * (1.0f / (float)(SSTV_FFT_N - 1u)))
                : vfp_cosf(two_pi * (float)i * (1.0f / (float)(SSTV_FFT_N - 1u)));
        sc->win[i] = 0.5f * (1.0f - c);
    }
    for (int i = 0; i < 256; ++i) {
        uint8_t r = (uint8_t)(i < 128 ? 0 : (i - 128) * 2);
        uint8_t g = (uint8_t)(i < 64 ? i * 2 : (i < 192 ? 128 + (i - 64) : 255));
        uint8_t b = (uint8_t)(i < 128 ? 20 + i : 148 - (i - 128));
        sc->wf_lut[i] = (uint16_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
    }
    if (work)
        sc->fft_cfg = K->dsp.fft_r2c_init(SSTV_FFT_N, work, &work_bytes);
}

static void scope_run_fft(struct sstv_scope *sc)
{
    if (!sc->fft_cfg || !K || !K->dsp.fft_r2c_exec)
        return;
    const unsigned N = SSTV_FFT_N;
    for (unsigned i = 0u; i < N; ++i)
        sc->fft_in[i] = (float)sc->ring[i] * (sc->win[i] * (1.0f / 32768.0f));
    K->dsp.fft_r2c_exec(sc->fft_cfg, sc->fft_in, sc->fft_cpx);

    const float bin_lo = 900.0f * (float)N / 16000.0f;
    const float bin_hi = 2600.0f * (float)N / 16000.0f;
    const float bin_span = bin_hi - bin_lo;
    const uint16_t wf_row = (uint16_t)(sc->wf_head % SSTV_SCOPE_WF_H);
    float best_m = 0.0f;
    float best_b = bin_lo;

    for (unsigned col = 0u; col < SSTV_FFT_BINS; ++col) {
        float bf = bin_lo + ((float)col / (float)(SSTV_FFT_BINS - 1u)) * bin_span;
        unsigned b0 = (unsigned)bf;
        if (b0 + 1u >= N / 2u) b0 = N / 2u - 2u;
        float r0 = sc->fft_cpx[2u * b0 + 0u], i0 = sc->fft_cpx[2u * b0 + 1u];
        float r1 = sc->fft_cpx[2u * (b0 + 1u) + 0u], i1 = sc->fft_cpx[2u * (b0 + 1u) + 1u];
        float m0 = r0 * r0 + i0 * i0;
        float m1 = r1 * r1 + i1 * i1;
        float mag2 = m0 + (m1 - m0) * (bf - (float)b0);
        if (mag2 > best_m) { best_m = mag2; best_b = bf; }

        float db = (mag2 > 1e-8f && K->dsp.fast_log10f) ? (10.0f * K->dsp.fast_log10f(mag2)) : -80.0f;
        float norm = (db + 60.0f) * (1.0f / 54.0f);
        if (norm < 0.0f) norm = 0.0f;
        if (norm > 1.0f) norm = 1.0f;

        uint8_t v = (uint8_t)(norm * 255.0f + 0.5f);
        sc->spec_bins[col] = (uint8_t)(((unsigned)sc->spec_bins[col] * 45u + (unsigned)v * 55u) / 100u);
        sc->wf_rows[wf_row][col] = sc->spec_bins[col];
    }
    sc->peak_hz = (uint16_t)(best_b * (16000.0f / (float)N) + 0.5f);
    sc->wf_head++;
    sc->frames++;
}

void sstv_scope_push(struct sstv_scope *sc, const int16_t *pcm, size_t count)
{
    if (!sc || !pcm || !count) return;
    size_t idx = 0u;
    while (idx < count) {
        size_t need = SSTV_FFT_N - sc->ring_fill;
        size_t take = (count - idx < need) ? (count - idx) : need;
        for (size_t i = 0u; i < take; ++i)
            sc->ring[sc->ring_fill + i] = pcm[idx + i];
        sc->ring_fill += (uint16_t)take;
        idx += take;

        if (sc->ring_fill >= SSTV_FFT_N) {
            scope_run_fft(sc);
            /* 50% overlap slide (256 samples = 16 ms step) */
            const unsigned half = SSTV_FFT_N / 2u;
            for (unsigned i = 0u; i < half; ++i)
                sc->ring[i] = sc->ring[i + half];
            sc->ring_fill = (uint16_t)half;
        }
    }
}
