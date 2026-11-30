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
    int  (*set_freq_hz)(uint8_t vfo, uint64_t hz);
    int  (*set_mode)(uint8_t vfo, uint8_t mode);
    int  (*set_filter_hz)(uint16_t hz);
    int  (*set_tx_power_dw)(uint16_t deciwatts);
    int  (*set_split_hz)(int enabled, uint64_t tx_vfo_hz);
    int  (*cw_key)(int down, uint8_t wpm);
    int  (*cw_send_text)(const char *ascii, uint8_t wpm);
    void (*cw_abort)(void);
    int  (*swr_open)(uint8_t span_idx);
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

/* Trusted Single-Plugin Exokernel Context passed into plugin_main(k). */
struct fxp_v2_ctx {
    uint32_t                   abi_version; /* FXP_ABI_VERSION (0x0200) */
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
};

typedef int (*fxp_v2_main_fn)(const struct fxp_v2_ctx *k);

struct fxp_plugin_entry {
    uint32_t       abi_version; /* 0x0200 */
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
