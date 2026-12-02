#ifndef FXP_SDK_H
#define FXP_SDK_H

#include "fxp_types.h"
#include "fxp_input.h"
#include "fxp_manifest.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void fxp_file_t;
typedef void fxp_dir_t;

struct fxp_gfx_ops {
    int  (*acquire_back)(struct fxp_fb_buf *out, int wait_vsync);
    void (*present)(void);
    void (*fill_rect)(struct fxp_surface *s, int x, int y, int w, int h, uint16_t color);
    void (*blend_rect)(struct fxp_surface *s, int x, int y, int w, int h, uint16_t color, uint8_t alpha255);
    void (*rect)(struct fxp_surface *s, int x, int y, int w, int h, uint16_t color);
    void (*round_card)(struct fxp_surface *s, int x, int y, int w, int h, int rad,
                       uint16_t c_top, uint16_t c_bot, uint16_t c_border, int glow);
    void (*pill)(struct fxp_surface *s, int x, int y, int w, int h, const char *lbl,
                 uint16_t accent, int active);
    void (*line)(struct fxp_surface *s, int x0, int y0, int x1, int y1, uint16_t color);
    void (*aa_line)(struct fxp_surface *s, float x0, float y0, float x1, float y1, uint16_t color, uint8_t alpha255);
    void (*aa_dot)(struct fxp_surface *s, float cx, float cy, float radius, uint16_t color, uint8_t alpha255);
    void (*text)(struct fxp_surface *s, int x, int y, const char *txt,
                 uint8_t font_px, uint16_t fg, uint16_t bg, uint32_t gfx_flags);
    void (*blit_rgb565)(struct fxp_surface *dst, int dx, int dy, int dw, int dh,
                        const uint16_t *src, int sw, int sh);
    void (*blit_indexed8)(struct fxp_surface *dst, int dx, int dy, int dw, int dh,
                          const uint8_t *src, int sw, int sh);
    void (*scale_bilinear_rgb565)(const uint16_t *src, int sw, int sh, uint16_t *dst, int dw, int dh);
    void (*blit_bilinear_rgb565)(struct fxp_surface *dst, int dx, int dy, int dw, int dh,
                                 const uint16_t *src, int sw, int sh);
    void (*ycbcr_to_rgb565)(const uint8_t *y, const uint8_t *cb, const uint8_t *cr, uint16_t *dst, uint32_t n);
    void (*rgb565_to_ycbcr)(const uint16_t *src, uint8_t *y, uint8_t *cb, uint8_t *cr, uint32_t n);
    void (*rgb565_to_bgr888)(const uint16_t *src, uint8_t *dst_bgr, uint32_t n);
    void (*rgb888_to_rgb565)(const uint8_t *src_rgb, uint16_t *dst, uint32_t n);
};

struct fxp_dsp_ops {
    void *(*fft_r2c_init)(uint32_t nfft, void *work_buf, size_t *io_bytes);
    void  (*fft_r2c_exec)(void *cfg, const float *in_real, float *out_cpx);
    void  (*vec_mul_f32)(float *dst, const float *a, const float *b, size_t n);
    void  (*fir_f32)(const float *x, const float *taps, float *y, uint32_t n_samp, uint32_t n_taps);
    void  (*biquad_f32)(const float *x, float *y, size_t n, const float coef[5], float state[2]);
    void  (*nco_mix_f32)(float *phase_io, float dphi, const float *in, float *out_i, float *out_q, size_t n);
    void  (*atan2_vec_f32)(const float *q, const float *i, float *angle_out, uint32_t n);
    void  (*goertzel_bank_f32)(const float *in, size_t n, const float *coeffs, float *pwr_out, size_t n_ch);
    void  (*cpx_mag2_db_u8)(const float *cpx, uint8_t *out, size_t bins, float scale, float bias);
    void  (*lut_blit_i8_to_565)(const uint8_t *src_i8, uint16_t *dst_565,
                                const uint16_t lut256[256], size_t sw, size_t dw);
    float (*fast_sinf)(float x);
    float (*fast_cosf)(float x);
    float (*fast_log10f)(float x);
    float (*fast_atan2f)(float y, float x);
};

struct fxp_rtos_ops {
    int  (*task_create)(void (*entry)(void *arg), void *arg,
                        void *stack_mem, size_t stack_bytes,
                        int prio, const char *name);
    int  (*task_join)(int handle, uint32_t timeout_ms);
    void (*delay_ms)(uint32_t ms);
    void (*yield)(void);
    int  (*flg_create)(void);
    void (*flg_delete)(int flgid);
    int  (*flg_set)(int flgid, uint32_t bits);
    int  (*flg_clear)(int flgid, uint32_t mask);
    int  (*flg_wait)(int flgid, uint32_t pattern, uint32_t mode,
                     uint32_t *out_ptn, uint32_t timeout_ms);
    int  (*sem_create)(int init_cnt, int max_cnt);
    void (*sem_delete)(int semid);
    int  (*sem_wait)(int semid, uint32_t timeout_ms);
    int  (*sem_signal)(int semid);
};

struct fxp_time_ops {
    uint32_t (*now_ms)(void);
    uint32_t (*now_us)(void);
    int      (*get_utc_sync)(struct fxp_time_sync *out);
    int      (*adjust_utc_ms)(int32_t delta_ms);
};

struct fxp_input_ops {
    int  (*poll)(struct fxp_input_event *out);
    void (*set_key_passthrough)(uint16_t key_code, int pass_through);
    void (*forward_key)(uint16_t key_code, uint8_t action);
    void (*set_dial_passthrough)(uint8_t dial_id, int pass_through);
    void (*beep)(uint8_t tone); /* 1=Click, 2=Confirm, 3=Error */
};

struct fxp_audio_ops {
    int    (*set_sample_rate)(uint32_t hz); /* 8000 / 12000 / 16000 */
    void   (*rx_enable)(int enabled, int notify_flgid, uint32_t notify_bit);
    size_t (*rx_read)(int16_t *pcm_out, size_t max_samples,
                      uint32_t *out_first_sample, uint32_t *out_irq_us);
    int    (*tx_available)(void);
    int    (*tx_start)(const struct fxp_tx_params *params, int notify_flgid, uint32_t notify_bit);
    size_t (*tx_space)(void);
    size_t (*tx_write)(const int16_t *pcm, size_t samples);
    int    (*tx_end)(void);
    void   (*tx_abort)(void);
    int    (*tx_state)(void);
    void   (*get_stream_info)(struct fxp_audio_info *out);
};

struct fxp_radio_ops {
    void (*get_state)(struct fxp_radio_state *out);
    int  (*get_tx_meter)(uint8_t *power_level, uint16_t *swr_x100);
    /* Unified internal DISPLAY <-> MAIN ASCII CAT RPC, not an external CAT port.
     * MAIN decides which command forms are permitted; unsupported commands are
     * rejected. A fire-and-forget return is not confirmation that MAIN executed it.
     *   cmd        : ASCII CAT ending with ';' (3..55 bytes), e.g. "SS05;".
     *   resp_out   : response buffer, or NULL for a fire-and-forget SET.
     *   resp_cap   : size of resp_out (response is always NUL-terminated).
     *   timeout_ms : max wait for MAIN's 0x43 reply (0 -> 200 ms default when resp_out given).
     * Returns >0 = response byte count, 0 = queued/OK (no response),
     *         -1 = MAIN CAT error ("?;"), -2 = timeout, -3 = invalid argument. */
    int  (*cat_cmd)(const char *cmd, char *resp_out, size_t resp_cap, uint32_t timeout_ms);
    void (*cw_abort)(void); /* P0 "KY00;" + "TX0;" and purge queued CW chunks */
    int  (*swr_start)(uint8_t span_idx);
    int  (*swr_stop)(void);
    int  (*swr_close)(void);
    int  (*swr_poll)(struct fxp_swr_status *out);
};

struct fxp_fs_ops {
    fxp_file_t *(*fopen)(const char *full_path, const char *mode);
    size_t      (*fread)(void *ptr, size_t bytes, fxp_file_t *f);
    size_t      (*fwrite)(const void *ptr, size_t bytes, fxp_file_t *f);
    int         (*fclose)(fxp_file_t *f);
    int         (*remove)(const char *full_path);
    int         (*rename)(const char *old_path, const char *new_path);
    int         (*mkdir)(const char *dir_path);
    int         (*stat)(const char *full_path, struct fxp_file_stat *out);
    fxp_dir_t  *(*opendir)(const char *dir_path);
    int         (*readdir)(fxp_dir_t *d, struct fxp_dir_entry *out);
    int         (*closedir)(fxp_dir_t *d);
};

/* Raw SDR/RSPI2 800-bin RF spectrum capture stream (control/SPAN via radio.cat_cmd "SS..."). */
struct fxp_scope_ops {
    void (*rx_enable)(int enabled, int notify_flgid, uint32_t notify_bit);
    int  (*rx_read)(struct fxp_scope_frame *out); /* 1 if frame copied, 0 if ring empty */
    void (*get_info)(uint32_t *out_total_frames, uint32_t *out_dropped_frames);
};

/* Trusted Single-Plugin Exokernel Context passed into plugin_main(k). */
struct fxp_v2_ctx {
    uint32_t                   abi_version; /* FXP_ABI_VERSION (0x0201) */
    uint32_t                   struct_size; /* sizeof(struct fxp_v2_ctx) */
    const struct fxp_mem_span *mem;         /* Raw free memory regions */
    size_t                     mem_count;

    void (*pump)(void);
    int  (*exit_requested)(void);

    struct fxp_gfx_ops   gfx;
    struct fxp_dsp_ops   dsp;
    struct fxp_rtos_ops  rtos;
    struct fxp_time_ops  time;
    struct fxp_input_ops input;
    struct fxp_audio_ops audio;
    struct fxp_radio_ops radio;
    struct fxp_fs_ops    fs;
    struct fxp_scope_ops scope;
};

static inline int fxp_has_scope(const struct fxp_v2_ctx *k)
{
    return k && k->struct_size >= __builtin_offsetof(struct fxp_v2_ctx, scope) + sizeof(k->scope) &&
           k->scope.rx_enable != NULL && k->scope.rx_read != NULL;
}

typedef int (*fxp_v2_main_fn)(const struct fxp_v2_ctx *k);

/* ---- Header-only CAT helpers (zero vtable bloat, freestanding, no libc) ----
 * Every helper is a thin ASCII formatter over k->radio.cat_cmd(). */

static inline void fxp_cat_put_dec9(char *p, uint64_t v)
{
    for (int i = 8; i >= 0; --i) {
        p[i] = (char)('0' + (v % 10u));
        v /= 10u;
    }
}

static inline int fxp_cat_set_freq_hz(const struct fxp_v2_ctx *k, uint8_t vfo, uint64_t hz)
{
    char cmd[13];
    cmd[0] = 'F';
    cmd[1] = (vfo & 1u) ? 'B' : 'A';
    fxp_cat_put_dec9(cmd + 2, hz);
    cmd[11] = ';';
    cmd[12] = '\0';
    return k->radio.cat_cmd(cmd, NULL, 0u, 0u);
}

static inline int fxp_cat_set_mode(const struct fxp_v2_ctx *k, uint8_t vfo, uint8_t mode)
{
    static const char tbl[12] = { '1', '2', '7', '3', '5', 'D', '4', 'B', '8', 'C', 'H', 'F' };
    char cmd[6];
    cmd[0] = 'M';
    cmd[1] = 'D';
    cmd[2] = (vfo & 1u) ? '1' : '0';
    cmd[3] = (mode < 12u) ? tbl[mode] : '2';
    cmd[4] = ';';
    cmd[5] = '\0';
    return k->radio.cat_cmd(cmd, NULL, 0u, 0u);
}

static inline int fxp_cat_set_filter_hz(const struct fxp_v2_ctx *k, uint16_t hz)
{
    uint32_t idx = (((uint32_t)hz + 75u) / 150u);
    if (idx < 1u) idx = 1u;
    if (idx > 23u) idx = 23u;
    char cmd[8];
    cmd[0] = 'S';
    cmd[1] = 'H';
    cmd[2] = '0';
    cmd[3] = '0';
    cmd[4] = (char)('0' + idx / 10u);
    cmd[5] = (char)('0' + idx % 10u);
    cmd[6] = ';';
    cmd[7] = '\0';
    return k->radio.cat_cmd(cmd, NULL, 0u, 0u);
}

static inline int fxp_cat_set_tx_power_dw(const struct fxp_v2_ctx *k, uint8_t spa_present, uint16_t deciwatts)
{
    uint32_t maxw = spa_present ? 100u : 10u;
    uint32_t watts = (((uint32_t)deciwatts + 5u) / 10u);
    if (watts < 1u) watts = 1u;
    if (watts > maxw) watts = maxw;
    char cmd[8];
    cmd[0] = 'P';
    cmd[1] = 'C';
    cmd[2] = spa_present ? '2' : '1';
    cmd[3] = (char)('0' + (watts / 100u) % 10u);
    cmd[4] = (char)('0' + (watts / 10u) % 10u);
    cmd[5] = (char)('0' + watts % 10u);
    cmd[6] = ';';
    cmd[7] = '\0';
    return k->radio.cat_cmd(cmd, NULL, 0u, 0u);
}

static inline int fxp_cat_set_split_hz(const struct fxp_v2_ctx *k, int enabled, uint64_t tx_vfo_hz)
{
    if (enabled) {
        int rc = fxp_cat_set_freq_hz(k, 1u, tx_vfo_hz);
        if (rc != 0) return rc;
        return k->radio.cat_cmd("FT1;", NULL, 0u, 0u);
    }
    return k->radio.cat_cmd("FT0;", NULL, 0u, 0u);
}

/* Queue ASCII CW text (<= 44 chars, already sanitized by the caller) into the
 * hardware CW memory 1 and key it. wpm 0 keeps the radio's current speed. */
static inline int fxp_cat_cw_send_text(const struct fxp_v2_ctx *k, const char *ascii, uint8_t wpm)
{
    if (!ascii || !ascii[0])
        return -3;
    if (wpm) {
        uint32_t w = wpm;
        if (w < 4u) w = 4u;
        if (w > 60u) w = 60u;
        char ks[7];
        ks[0] = 'K';
        ks[1] = 'S';
        ks[2] = '0';
        ks[3] = (char)('0' + w / 10u);
        ks[4] = (char)('0' + w % 10u);
        ks[5] = ';';
        ks[6] = '\0';
        int rc = k->radio.cat_cmd(ks, NULL, 0u, 0u);
        if (rc != 0) return rc;
    }
    char km[52];
    size_t n = 0u;
    km[n++] = 'K';
    km[n++] = 'M';
    km[n++] = '1';
    for (size_t i = 0u; ascii[i] && i < 44u; ++i)
        km[n++] = ascii[i];
    km[n++] = ';';
    km[n] = '\0';
    int rc = k->radio.cat_cmd(km, NULL, 0u, 0u);
    if (rc != 0) return rc;
    return k->radio.cat_cmd("KY01;", NULL, 0u, 0u);
}

struct fxp_plugin_entry {
    uint32_t       abi_version; /* 0x0201 */
    uint32_t       struct_size;
    fxp_v2_main_fn on_main;
};

#define FXP_DECLARE_PLUGIN(main_fn) \
    __attribute__((section(".fxp_entry"), aligned(4), used)) \
    const struct fxp_plugin_entry fxp_plugin_entry = { \
        FXP_ABI_VERSION, \
        sizeof(struct fxp_plugin_entry), \
        (main_fn) \
    }

/* Inline helper: convert UTC microseconds since Unix epoch to broken-down fxp_datetime. */
static inline void fxp_utc_us_to_datetime(const struct fxp_time_sync *ts, struct fxp_datetime *out)
{
    if (!ts || !out)
        return;
    uint64_t tot_s = ts->utc_us / 1000000ull;
    uint32_t ms = (uint32_t)((ts->utc_us % 1000000ull) / 1000ull);
    uint32_t sod = (uint32_t)(tot_s % 86400ull);
    int64_t z = (int64_t)(tot_s / 86400ull) + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    uint32_t doe = (uint32_t)(z - era * 146097);
    uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    int64_t y = (int64_t)yoe + era * 400;
    uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    uint32_t mp = (5u * doy + 2u) / 153u;
    uint32_t d = doy - (153u * mp + 2u) / 5u + 1u;
    uint32_t m = mp + (mp < 10u ? 3u : (uint32_t)-9);
    if (m <= 2u)
        y += 1;

    out->year = (uint16_t)y;
    out->month = (uint8_t)m;
    out->day = (uint8_t)d;
    out->hour = (uint8_t)(sod / 3600u);
    out->min = (uint8_t)((sod % 3600u) / 60u);
    out->sec = (uint8_t)(sod % 60u);
    out->ms = (uint16_t)ms;
    out->gps_locked = ts->locked;
    out->time_source = ts->source;
    out->reserved = 0u;
}

#ifdef __cplusplus
}
#endif

#endif /* FXP_SDK_H */
