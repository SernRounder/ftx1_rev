#ifndef FXP_SSTV_APP_H
#define FXP_SSTV_APP_H

#include "../../include/fxp_sdk.h"
#include "../../sdk_rt/fxp_sdk_rt.h"

#define SSTV_APP_MAGIC       0x53535432u /* "SST2" */
#define SSTV_CFG_SCHEMA_VER  2u

enum {
    SSTV_IMG_W          = 320u,
    SSTV_IMG_W_MAX      = 800u,
    SSTV_IMG_H_R36      = 240u,
    SSTV_IMG_H_PD120    = 248u,
    SSTV_IMG_H_STD_MAX  = 256u,
    SSTV_IMG_H_PD180    = 496u,
    SSTV_IMG_H_PD290    = 616u,
    SSTV_IMG_H_MAX      = 616u,
    SSTV_SAMPLE_RATE    = 16000u,
    SSTV_TX_BLK_SAMPLES = 800u,
    SSTV_FIR_RING       = 64u,
    SSTV_HIST_LEN       = 16384u, /* Covers full 937 ms PD290 line @ 16 kHz */
    SSTV_PREVIEW_SAMP   = SSTV_IMG_W * 6u,
    SSTV_RX_BLK_SAMPLES = 2000u,
    SSTV_IO_STACK_BYTES = 8192u,
    SSTV_SMALL_IMG_PX   = SSTV_IMG_W * SSTV_IMG_H_STD_MAX,
    SSTV_LARGE_IMG_PX   = SSTV_IMG_W_MAX * SSTV_IMG_H_MAX,
    SSTV_SCOPE_W        = 328u,
    SSTV_SCOPE_H        = 108u,

    SSTV_FFT_N          = 512u,
    SSTV_FFT_BINS       = 60u,
    SSTV_SCOPE_WF_H     = 76u,
    SSTV_SCOPE_SPEC_H   = 28u,

    SSTV_GALLERY_CAP    = 6u,
    SSTV_MAX_PATH       = 96u,
    SSTV_FILE_NAME_CAP  = 48u,
    SSTV_OVERLAY_MAX    = 28u
};

enum sstv_mode_id {
    SSTV_MODE_AUTO       = 0u,
    SSTV_MODE_ROBOT36    = 1u,
    SSTV_MODE_MARTIN_M1  = 2u,
    SSTV_MODE_MARTIN_M2  = 3u,
    SSTV_MODE_SCOTTIE_S1 = 4u,
    SSTV_MODE_SCOTTIE_S2 = 5u,
    SSTV_MODE_PD120      = 6u,
    SSTV_MODE_PD180      = 7u,
    SSTV_MODE_PD290      = 8u,
    SSTV_MODE_COUNT      = 9u
};

enum {
    SSTV_R36_VIS_CODE   = 8u,
    SSTV_S2_VIS_CODE    = 56u,
    SSTV_S1_VIS_CODE    = 60u,
    SSTV_M2_VIS_CODE    = 40u,
    SSTV_M1_VIS_CODE    = 44u,
    SSTV_PD290_VIS_CODE = 94u,
    SSTV_PD120_VIS_CODE = 95u,
    SSTV_PD180_VIS_CODE = 96u,
    SSTV_VIS_NONE       = 254u,
    SSTV_VIS_INVALID    = 255u
};

enum sstv_rx_flag {
    SSTV_FLAG_SYNC_OK       = 1u << 0,
    SSTV_FLAG_RESYNCED      = 1u << 1,
    SSTV_FLAG_FRAME_START   = 1u << 2,
    SSTV_FLAG_FRAME_DONE    = 1u << 3,
    SSTV_FLAG_FRAME_PARTIAL = 1u << 4,
    SSTV_FLAG_LATE_LOCK     = 1u << 5,
    SSTV_FLAG_BAD_VIS       = 1u << 6
};

enum sstv_rx_phase {
    RX_STATE_HUNT_LEADER    = 0u,
    RX_STATE_BREAK_OR_START = 1u,
    RX_STATE_LEADER2        = 2u,
    RX_STATE_VIS            = 3u,
    RX_STATE_SYNC0          = 4u,
    RX_STATE_DECODE         = 5u,
    RX_STATE_RESYNC_LINE    = 6u
};

enum sstv_view_scale {
    SCALE_FIT = 0u,
    SCALE_1X1 = 1u,
    SCALE_FILL = 2u,
    SCALE_4_3 = 3u
};

enum sstv_test_card_style {
    CARD_SMPTE     = 0u,
    CARD_GRID_BARS = 1u,
    CARD_GRAY_RAMP = 2u
};

enum sstv_tx_phase {
    SSTV_TX_IDLE = 0u,
    SSTV_TX_SENDING,
    SSTV_TX_DRAINING,
    SSTV_TX_STOPPING
};

typedef struct sstv_hunt_slot {
    uint64_t last_seq;
    int16_t  last_q2;
    uint8_t  matches;
    uint8_t  parity;
} sstv_hunt_slot_t;

typedef void (*sstv_line_cb_t)(uint16_t line_idx, const uint8_t *rgb888, uint32_t flags, void *user);
typedef int  (*sstv_row_cb_t)(uint16_t row_idx, uint8_t *rgb888_out, void *user);

typedef struct sstv_vfp_rx {
    sstv_line_cb_t on_line;
    void          *user;
    uint8_t        mode_filter;
    uint8_t        late_lock_enabled;
    uint8_t        state;
    uint8_t        missed_syncs;
    uint8_t        need_resync_flag;
    uint8_t        align_sep_parity;
    uint8_t        have_even;
    uint8_t        have_last_cb;
    uint8_t        have_last_cr;
    uint8_t        leader_drop_cnt;
    uint8_t        mode;
    uint8_t        mode_id;
    uint8_t        afc_fixed;
    uint8_t        late_lock;
    uint8_t        late_good_syncs;
    uint8_t        seg_stage;
    uint8_t        scottie_have_gb;
    uint8_t        vis_symbol;
    uint8_t        vis_word;
    uint8_t        vis_bad;
    uint8_t        vis_code;
    sstv_hunt_slot_t hunt[SSTV_MODE_COUNT];
    uint64_t       hunt_pulse_last_seq;
    int16_t        afc_manual_q2;
    int16_t        slant_ppm;
    uint8_t        seq_valid;
    uint64_t       ring_head_seq;
    uint64_t       expected_seq;
    uint64_t       state_start_seq;
    uint64_t       vis_t0_seq;
    uint64_t       resync_min_seq;
    uint64_t       anchor_seq;
    int32_t        anchor_frac_q12;
    int32_t        line_period_q12;
    uint32_t       fir_pos;
    uint32_t       fir_valid;
    float          fir_hist[SSTV_FIR_RING];
    float          prev_i;
    float          prev_q;
    float          env_lpf;
    int32_t        sum16;
    int32_t        sum64;
    int16_t        freq_ring[SSTV_HIST_LEN];
    uint16_t       leader_q2;
    int16_t        df_q2;
    uint16_t       line_idx;
    uint16_t       lines_emitted;
    uint32_t       tone_run;
    int32_t        tone_sum;
    uint8_t        even_y[SSTV_IMG_W_MAX];
    uint8_t        even_cr[SSTV_IMG_W_MAX];
    uint8_t        last_cb[SSTV_IMG_W_MAX];
    uint8_t        last_cr[SSTV_IMG_W_MAX];
    uint8_t        odd_y[SSTV_IMG_W_MAX];
    uint8_t        odd_cb[SSTV_IMG_W_MAX];
    uint8_t        rgb_out[SSTV_IMG_W_MAX * 3u];
} sstv_vfp_rx_t;

typedef struct sstv_vfp_tx {
    uint8_t       mode_id;
    uint8_t       vis_code;
    uint16_t      width;
    uint16_t      height;
    sstv_row_cb_t fetch_row;
    void         *user;
    uint8_t       stage;
    uint8_t       sub_idx;
    uint8_t       vis_step;
    uint8_t       ch_idx;
    uint8_t       pair_loaded;
    uint8_t       aborted;
    uint16_t      line_idx;
    uint32_t      sample_total;
    uint32_t      phase;
    uint32_t      phase_inc;
    uint32_t      seg_len;
    uint32_t      seg_pos;
    int32_t       seg_frac_q12;
    uint8_t       scan_stride;
    const uint8_t *scan_ptr;
    uint8_t       y_even[SSTV_IMG_W_MAX];
    uint8_t       y_odd[SSTV_IMG_W_MAX];
    uint8_t       cr[SSTV_IMG_W_MAX];
    uint8_t       cb[SSTV_IMG_W_MAX];
    uint8_t       cb1[SSTV_IMG_W_MAX];
    uint8_t       cr1[SSTV_IMG_W_MAX];
    uint8_t       row_tmp[SSTV_IMG_W_MAX * 3u];
} sstv_vfp_tx_t;

struct sstv_config {
    uint32_t magic;
    uint8_t  rx_mode_idx;
    uint8_t  tx_mode_idx;
    uint8_t  late_lock;
    uint8_t  autosave;
    uint8_t  tx_confirm;
    uint8_t  view_scale;
    uint8_t  afc_fixed;
    int16_t  afc_manual_hz;
    int16_t  slant_ppm;
    uint8_t  overlay_en;
    uint8_t  test_style;
    char     overlay_text[SSTV_OVERLAY_MAX + 4u];
};

struct sstv_gallery_entry {
    char     name[SSTV_FILE_NAME_CAP];
};

struct sstv_scope {
    int16_t   ring[SSTV_FFT_N];
    uint16_t  ring_fill;
    float     win[SSTV_FFT_N];
    float     fft_in[SSTV_FFT_N];
    float     fft_cpx[SSTV_FFT_N + 2u];
    void     *fft_cfg;
    uint8_t   spec_bins[SSTV_FFT_BINS];
    uint8_t   wf_rows[SSTV_SCOPE_WF_H][SSTV_FFT_BINS];
    uint16_t  wf_head;
    uint16_t  peak_hz;
    uint32_t  frames;
    uint16_t  wf_lut[256];
};

enum sstv_page {
    SSTV_OPERATE, SSTV_FILES, SSTV_SETUP, SSTV_FULLVIEW, SSTV_OVERLAY, SSTV_CONFIRM
};

struct sstv_save_job {
    const uint16_t *img; /* Held immutable until the worker is joined. */
    uint16_t width;
    uint16_t height;
    int result;
    char filename[SSTV_FILE_NAME_CAP];
    uint8_t row[SSTV_IMG_W_MAX * 3u + 4u];
};

struct sstv_app {
    struct sstv_config cfg;
    sstv_vfp_rx_t rx;
    sstv_vfp_tx_t tx;
    struct sstv_scope scope;

    uint16_t *small_img;
    uint16_t *large_img;
    uint16_t *rx_img;
    uint16_t *rx_write;
    uint16_t *tx_img;
    uint16_t *loading_img;
    uint16_t rx_img_w, rx_img_h, rx_lines_decoded;
    uint16_t tx_img_w, tx_img_h;
    uint8_t rx_mode_id, rx_complete, rx_partial, rx_late, pcm_active;
    uint8_t loading_bmp, autosave_pending;
    char rx_saved_name[SSTV_FILE_NAME_CAP];
    char tx_filename[SSTV_FILE_NAME_CAP];
    uint32_t rx_save_seq;
    int save_task;
    struct sstv_save_job save;
    _Alignas(8) uint8_t io_stack[SSTV_IO_STACK_BYTES];
    uint8_t bmp_row[1600u * 4u];

    int16_t rx_pcm[SSTV_RX_BLK_SAMPLES];
    int16_t tx_pcm[SSTV_TX_BLK_SAMPLES];
    size_t tx_pending, tx_written;
    uint32_t tx_start_ms, tx_stop_ms, tx_lease_ms, tx_underruns;
    uint64_t tx_freq_hz;
    uint8_t tx_radio_mode, tx_phase, tx_keyed, tx_source_done;
    uint16_t tx_lead_rem, tx_tail_rem;

    uint32_t last_rx_sample;
    uint64_t rx_sample_epoch;
    uint8_t rx_seq_valid;
    uint8_t page, full_parent, confirm_parent, view_is_tx, dirty, done;
    int16_t touch_x, touch_y;
    uint8_t touch_down;
    uint32_t last_draw_ms;
    const char *status;
    char overlay_edit[SSTV_OVERLAY_MAX + 1u];

    unsigned gallery_offset, gallery_count;
    uint8_t gallery_more;
    struct sstv_gallery_entry gallery[SSTV_GALLERY_CAP];
};

extern const struct fxp_v2_ctx *K;

/* ---- sstv_dsp.c ---- */
void     sstv_dsp_rx_init(sstv_vfp_rx_t *ctx, sstv_line_cb_t on_line, void *user);
void     sstv_dsp_rx_set_mode_filter(sstv_vfp_rx_t *ctx, uint8_t filter_mode);
void     sstv_dsp_rx_set_late_lock(sstv_vfp_rx_t *ctx, uint8_t enabled);
void     sstv_dsp_rx_set_afc(sstv_vfp_rx_t *ctx, uint8_t fixed, int16_t offset_hz);
void     sstv_dsp_rx_set_slant(sstv_vfp_rx_t *ctx, int16_t ppm);
void     sstv_dsp_rx_reset(sstv_vfp_rx_t *ctx);
void     sstv_dsp_rx_flush(sstv_vfp_rx_t *ctx);
int      sstv_dsp_rx_feed(sstv_vfp_rx_t *ctx, const int16_t *pcm16, size_t n_samples, uint64_t sample_seq);
int16_t  sstv_dsp_rx_df_hz(const sstv_vfp_rx_t *ctx);
void     sstv_dsp_rx_preview_row(const sstv_vfp_rx_t *ctx, uint16_t rgb565[SSTV_IMG_W]);

void     sstv_dsp_tx_init(sstv_vfp_tx_t *ctx, uint8_t mode_id, sstv_row_cb_t fetch_row, void *user);
size_t   sstv_dsp_tx_pull(sstv_vfp_tx_t *ctx, int16_t *pcm16_out, size_t max_samples);
uint32_t sstv_mode_tx_lease_ms(uint8_t mode_id);
uint8_t  sstv_mode_id_from_vis(uint8_t vis_code);
uint8_t  sstv_mode_vis_from_id(uint8_t mode_id);
uint16_t sstv_mode_width_from_id(uint8_t mode_id);
uint16_t sstv_mode_height_from_id(uint8_t mode_id);
const char *sstv_mode_short_name(uint8_t mode_id);
const char *sstv_mode_full_name(uint8_t mode_id);

void     sstv_dsp_rgb888_to_rgb565(const uint8_t *rgb888, uint16_t *rgb565_out, size_t n_pixels);
void     sstv_dsp_rgb565_to_rgb888(const uint16_t *rgb565, uint8_t *rgb888_out, size_t n_pixels);

void     sstv_scope_init(struct sstv_scope *sc, void *work, size_t work_bytes);
void     sstv_scope_push(struct sstv_scope *sc, const int16_t *pcm, size_t count);

/* ---- sstv_bmp.c ---- */
uint16_t *sstv_ensure_img_buf(struct sstv_app *s, int is_tx, uint16_t w, uint16_t h);
void     sstv_fill_img_black(uint16_t *img, uint16_t w, uint16_t h);
int      sstv_bmp_load_tx(struct sstv_app *s, const char *filename);
int      sstv_bmp_save_rx(struct sstv_app *s);
int      sstv_gen_test_card(struct sstv_app *s, uint8_t style);
void     sstv_overlay_composite_row(const struct sstv_app *s, uint16_t row_idx,
                                    uint16_t dst_w, uint16_t dst_h, uint8_t *rgb888_row);
void     sstv_gallery_refresh(struct sstv_app *s);
int      sstv_config_read(struct sstv_config *cfg);
int      sstv_config_write(const struct sstv_config *cfg);
void     sstv_bmp_poll_save(struct sstv_app *s, int wait);

/* ---- sstv_canvas.c ---- */
void     sstv_draw(struct sstv_app *s);
void     sstv_handle_touch(struct sstv_app *s, int x, int y);

/* ---- sstv_app.c ---- */
void     sstv_back(struct sstv_app *s);
void     sstv_request_tx(struct sstv_app *s);
void     sstv_start_tx(struct sstv_app *s);
void     sstv_stop_tx(struct sstv_app *s, const char *message);
void     sstv_apply_dsp_cfg(struct sstv_app *s);
void     sstv_reset_config(struct sstv_app *s);
void     sstv_clear_rx(struct sstv_app *s);
void     sstv_poll_rx(struct sstv_app *s);
void     sstv_adjust_afc(struct sstv_app *s, int delta_hz);
const char *sstv_qsy_label(unsigned idx);
void     sstv_qsy(struct sstv_app *s, unsigned idx);

#endif /* FXP_SSTV_APP_H */
