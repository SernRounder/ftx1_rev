#ifndef FXP_FT8_APP_H
#define FXP_FT8_APP_H

#include "../../include/fxp_sdk.h"
#include "../../sdk_rt/fxp_sdk_rt.h"
#include "../../sdk_lib/fxp_tlsf.h"

#define FT8_APP_MAGIC       0x46543832u /* "FT82" */
#define FT8_CFG_SCHEMA_VER  2u

#define FT8_CFG_DIR         "I:\\FTX-1\\PLUGINS\\DATA\\ft8"
#define FT8_CFG_PATH        "I:\\FTX-1\\PLUGINS\\DATA\\ft8\\config.bin"
#define FT8_CFG_TMP_PATH    "I:\\FTX-1\\PLUGINS\\DATA\\ft8\\config.tmp"
#define FT8_LOG_DIR         "I:\\FTX-1\\LOG"
#define FT8_LOG_PATH        "I:\\FTX-1\\LOG\\FXP_LOG.ADI"

enum {
    PAGE_OPERATE = 1,
    PAGE_TX      = 2,
    PAGE_BANDS   = 3,
    PAGE_SETUP   = 4,
};

enum {
    KB_NONE      = 0,
    KB_MY_CALL   = 1,
    KB_MY_GRID   = 2,
    KB_DX_CALL   = 3,
    KB_FREE_TEXT = 4,
};

enum ft8_mode { MODE_FT8, MODE_FT4, MODE_JS8, MODE_COUNT };

struct ft8_mode_spec {
    const char *name;
    uint16_t period_ms;
    uint16_t capture_ms;
    uint16_t signal_ms;
    uint16_t symbol_samples;
    uint8_t symbols;
};

extern const struct ft8_mode_spec ft8_modes[MODE_COUNT];

enum {
    FT8_AUDIO_STACK_BYTES  = 8u * 1024u,
    FT8_DECODE_STACK_BYTES = 32u * 1024u,

    FT8_AUD_FLG_WAKE       = 1u << 0,
    FT8_DEC_FLG_WAKE       = 1u << 0,
};

enum {
    FT8_CANVAS_W    = 800,
    FT8_CANVAS_H    = 336,
    FT8_ZONE_A_H    = 108,
    FT8_LEFT_COL_W  = 44,
    FT8_WF_X        = 44,
    FT8_WF_W        = 756,
    FT8_SPEC_Y      = 0,
    FT8_SPEC_H      = 38,
    FT8_WF_Y        = 38,
    FT8_WF_H        = 70,
    FT8_ZONE_B_Y    = 108,
    FT8_ZONE_B_H    = 22,
    FT8_ZONE_C_Y    = 130,
    FT8_ZONE_C_H    = 206,

    /* V2.0 8 kHz Sample Rate & 2560-pt Radix-5x512 FFT */
    FT8_SAMPLE_RATE     = 8000,
    FT8_PERIOD_MS       = 15000,
    FT8_SYMBOL_SAMPLES  = 1280,
    FT8_NFFT            = 2560,
    FT8_MIN_BIN         = 32,   /* 32 * 6.25 = 200 Hz */
    FT8_NUM_BINS        = 449,
    FT8_MAX_BLOCKS      = 93,
    FT8_PCM_CAP         = 15 * FT8_SAMPLE_RATE, /* 120,000 samples = 240 KiB */
    FT8_CANDIDATES      = 120,
    FT8_WF_VIS_ROWS     = 108,  /* 108 * 448 = 48,384 B */
    FT8_WF_VIS_BINS     = 448,

    FT8_TX_SYMBOLS      = 79,
    FT8_MAX_TX_SYMBOLS  = 105,
    JS8_TX_FRAMES       = 4,
    JS8_TEXT_CHARS      = 33,
    FT8_TX_SPS          = 1280,
    FT8_TX_MIN_HZ       = 200,
    FT8_TX_MAX_HZ       = 2800,
    FT8_TX_DEFAULT_HZ   = 1500,

    FT8_MAX_RESULTS     = 24,
    FT8_MESSAGE_CHARS   = 128,
    FT8_DISTANCE_UNKNOWN= 0xFFFFu,
    FT8_REPORT_BIAS     = 64,
    FT8_SPLIT_ROWS      = 6,
    FT8_WIDE_ROWS       = 8,
    FT8_RECENT_QSOS     = 16,
    FT8_WORKED_CAP      = 256,
    FT8_FULL_PREVIEW    = 24,

    FT8_ALIGN_TIMEOUT_MS  = 30000,
    FT8_ALIGN_WIN_SAMPLES = 800,
    FT8_ALIGN_MIN_PWR     = 100,
};

enum ft8_tx_msg_idx {
    FT8_TX_1 = 0, FT8_TX_2 = 1, FT8_TX_3 = 2, FT8_TX_4 = 3, FT8_TX_5 = 4, FT8_TX_CQ = 5, FT8_TX_FREE = 6, FT8_TX_MESSAGES = 7,
};

enum ft8_sort_order { FT8_SORT_RARE = 0, FT8_SORT_DB = 1, FT8_SORT_KM = 2 };
enum ft8_tx_phase   { FT8_TX_IDLE = 0, FT8_TX_ARMED, FT8_TX_SENDING, FT8_TX_DRAINING, FT8_TX_FAULT };
enum ft8_auto_state { AUTO_OFF = 0, AUTO_READY, AUTO_POSTED, AUTO_TX, AUTO_RX };
enum ft8_align_state{ ALIGN_IDLE = 0, ALIGN_WAIT, ALIGN_SET, ALIGN_MISS, ALIGN_NO_RTC };

struct ft8_config {
    uint32_t magic;
    uint16_t tx_offset_hz;
    int16_t  time_offset_ms;
    int16_t  utc_tz_min;
    uint8_t  offset_configured;
    uint8_t  tx_slot;
    uint8_t  tx_hold;
    uint8_t  sort_mode;
    uint8_t  auto_qso;
    uint8_t  retries;
    int8_t   cq_rounds;
    uint8_t  tap_mode;
    uint8_t  view_mode;
    uint8_t  end_with_rr73;
    char     my_call[14];
    char     my_grid[8];
    char     free_text[16];
};

struct ft8_rx_row {
    char     text[FT8_MESSAGE_CHARS];
    int8_t   snr_db;
    uint16_t frequency_hz;
    int16_t  offset_ms;
    uint8_t  recipient;
    uint8_t  sender;
    uint16_t distance_km;
    int16_t  dt_ms;
    uint8_t  worked;
    uint8_t  has_my;
    uint8_t  is_cq;
    uint8_t  slot_parity;
};

struct ft8_full_peer {
    char     call[14];
    uint16_t hz;
    uint16_t km;
    int8_t   db;
    uint8_t  step;
};

struct ft8_worked_entry {
    char    call[14];
    uint8_t band_id;
};

struct ft8_dsp_ctx;

struct ft8_app {
    const struct fxp_v2_ctx *k;
    struct fxp_tlsf_pool fast_pool;
    struct fxp_tlsf_pool bulk_pool;
    uint8_t  has_fast_pool;

    int      aud_flg;
    int      dec_flg;
    int      state_sem;
    int      aud_task;
    int      dec_task;
    volatile int stop_req;
    uint8_t  running;

    struct ft8_config cfg;
    struct ft8_dsp_ctx *dsp;

    uint8_t  *wf_vis;
    uint32_t  wf_vis_head;
    uint16_t  wf_lut[256];
    float     spec_live[FT8_NUM_BINS];
    float     spec_peak[FT8_NUM_BINS];
    float     af_smooth;
    float     af_peak_hold;

    uint8_t  cur_page;
    volatile uint8_t ui_dirty;
    uint32_t last_draw_ms;
    char     toast_msg[48];
    uint32_t toast_until_ms;

    uint8_t  kb_target;
    uint8_t  kb_max_len;
    uint8_t  kb_shift;
    char     kb_title[20];
    char     kb_buf[JS8_TEXT_CHARS];
    char     js8_text[JS8_TEXT_CHARS];
    char     js8_detail[FT8_MESSAGE_CHARS];

    int      rtc_prev_sec;
    uint64_t last_slot;
    uint16_t slot_elapsed_ms;
    uint8_t  mode;
    uint8_t  align_state;
    volatile uint8_t  align_active;
    volatile uint8_t  align_edge_ready;
    volatile uint64_t align_edge_boundary_utc_us;
    uint32_t align_start_ms;
    uint64_t align_win_energy;
    uint32_t align_win_samples;
    uint32_t align_win_count;
    uint32_t align_prev_pwr;
    uint32_t align_older_pwr;
    uint32_t align_cand_bg;
    uint64_t align_cand_boundary_utc_us;
    uint8_t  align_cand_active;
    uint8_t  align_cand_rising;
    int32_t  align_last_rem_s;

    uint8_t  slot_sealed;
    uint8_t  slot_parity;
    volatile uint8_t  dec_pending;
    volatile uint32_t decode_runs;

    struct ft8_rx_row slot_rows[2][FT8_MAX_RESULTS];
    struct ft8_rx_row rx_tmp_rows[FT8_MAX_RESULTS];
    uint8_t  slot_total[2];
    uint8_t  slot_page[2];
    int32_t  slot_dt_sum;
    uint16_t slot_dt_cnt;
    int16_t  avg_dt_ms;
    uint8_t  has_avg_dt;

    struct ft8_rx_row wide_rows[FT8_MAX_RESULTS * 2];
    uint8_t  wide_count;
    uint8_t  wide_page;
    int8_t   focus_row;

    char     dx_call[14];
    char     dx_grid[8];
    uint16_t rx_offset_hz;
    uint8_t  tx_report;
    uint8_t  tx_selection;
    volatile uint8_t tx_phase;
    uint8_t  tx_tones[FT8_MAX_TX_SYMBOLS];
    uint8_t  js8_tx_tones[JS8_TX_FRAMES][FT8_TX_SYMBOLS];
    uint8_t  js8_tx_frames;
    uint8_t  js8_tx_frame;
    uint16_t js8_tx_offset_hz;
    uint64_t js8_tx_vfo_hz;
    uint64_t js8_next_slot;
    char     tx_text[FT8_MESSAGE_CHARS];
    uint16_t tx_audio_hz;
    uint8_t  tx_split_active;
    uint8_t  tx_split_seen_ever;
    uint64_t tx_split_rx_hz;
    uint32_t tx_arm_ms;
    uint32_t tx_start_ms;
    uint32_t tx_lead_rem;
    uint16_t tx_pcm_size;
    uint16_t tx_pcm_sent;
    uint32_t tx_frame_freq_hz;
    uint16_t tx_frame_pwr_dw;

    char     pending_call[14];
    char     pending_grid[8];
    char     pending_rst_sent[6];
    char     pending_rst_rcvd[6];
    char     last_logged_call[14];

    uint8_t  auto_state;
    uint8_t  full_enabled;
    uint16_t full_done;
    int16_t  full_cq_left;
    uint8_t  full_count;
    struct ft8_full_peer full_queue[FT8_FULL_PREVIEW];

    struct ft8_worked_entry worked[MODE_FT4 + 1][FT8_WORKED_CAP];
    uint16_t worked_count[MODE_FT4 + 1];
    struct fxp_qso_record recent_qsos[FT8_RECENT_QSOS];
    uint8_t  recent_count;
    uint32_t total_logged;

    uint8_t  fast_step;
    int16_t  rx_audio_tmp[1024];
    int16_t  tx_audio_tmp[512];
};

extern const struct fxp_v2_ctx *K;
extern struct ft8_app *S;

/* ---- ft8_dsp.c ---- */
void *ft8_mem_alloc_fast(size_t bytes, size_t align);
void *ft8_mem_alloc_bulk(size_t bytes, size_t align);

struct ft8_dsp_ctx *ft8_dsp_init(const struct fxp_v2_ctx *k,
                                 float *spec_live, float *spec_peak,
                                 uint8_t *wf_vis, uint32_t *wf_vis_head,
                                 int state_sem);
void     ft8_dsp_begin_slot(struct ft8_dsp_ctx *dsp, uint32_t locator, enum ft8_mode mode);
void     ft8_dsp_clear_results(struct ft8_dsp_ctx *dsp);
size_t   ft8_dsp_push_pcm(struct ft8_dsp_ctx *dsp, const int16_t *pcm, size_t count, int *new_block);
int      ft8_dsp_slot_ready(const struct ft8_dsp_ctx *dsp);
int      ft8_dsp_prepare_decode(struct ft8_dsp_ctx *dsp, uint8_t parity);
void     ft8_dsp_run_decode(struct ft8_dsp_ctx *dsp, const volatile int *stop_req);
int      ft8_dsp_worker_busy(const struct ft8_dsp_ctx *dsp);
size_t   ft8_dsp_take_decoded(struct ft8_dsp_ctx *dsp, struct ft8_rx_row *out, size_t cap,
                              uint8_t *out_parity, int *out_is_first_batch);
unsigned ft8_dsp_samples(const struct ft8_dsp_ctx *dsp);

int    ft8_dsp_tx_encode(enum ft8_mode mode, const char *text, int free_text, uint8_t *tones);
int    ft8_dsp_tx_start(struct ft8_dsp_ctx *dsp, enum ft8_mode mode, const uint8_t *tones, unsigned freq_hz);
size_t ft8_dsp_tx_next(struct ft8_dsp_ctx *dsp, int16_t *pcm, size_t cap);
int    ft8_dsp_tx_done(const struct ft8_dsp_ctx *dsp);

uint32_t ft8_loc_parse(const char *text);
uint32_t ft8_loc_from_coords(int32_t lat_e6, int32_t lon_e6);
void     ft8_loc_format(uint32_t grid, char out[7]);
uint16_t ft8_loc_distance_km(uint32_t local_grid, uint32_t remote_grid);

/* ---- ft8_log.c ---- */
int  ft8_cfg_load(struct ft8_config *cfg);
int  ft8_cfg_save(const struct ft8_config *cfg);
void ft8_log_refresh_recent(void);
int  ft8_log_is_worked(const char *call, uint64_t freq_hz);
void ft8_log_record_qso(const char *call, const char *grid, uint64_t freq_hz,
                        const char *rst_s, const char *rst_r, uint16_t pwr_dw, const char *my_grid);

/* ---- ft8_ui_canvas.c ---- */
void ft8_ui_init_lut(uint16_t lut[256]);
void ft8_ui_draw_frame(struct ft8_app *app);
void ft8_ui_handle_touch(uint8_t act, int x, int y);
void ft8_ui_open_kb(uint8_t target, const char *title, const char *init_text, uint8_t max_len);

/* ---- ft8_app.c helpers ---- */
void ft8_app_toast(const char *msg, uint32_t duration_ms);
void ft8_app_on_row_select(const struct ft8_rx_row *row, int auto_trigger);
void ft8_app_apply_avg_dt(void);
void ft8_app_toggle_tx_slot(void);
unsigned ft8_app_tx_offset_hz(void);
void ft8_app_select_mode(enum ft8_mode mode);
void ft8_app_toggle_view_mode(void);
void ft8_app_cycle_page_list(int col_or_wide);
void ft8_app_arm_tx(unsigned sel);
void ft8_app_halt_tx(void);
void ft8_app_align_toggle(void);
void ft8_app_apply_offset_delta(int32_t new_offset_ms);
void ft8_app_reset_offset(void);
void ft8_app_reset_defaults(void);
void ft8_app_select_band(unsigned idx);
void ft8_app_save_cfg(int show_toast);
void ft8_app_get_utc_adjusted(struct fxp_datetime *out, int tz_min);
void ft8_app_band_label(uint64_t hz, char *out, size_t cap);
int  ft8_app_build_std_msg(unsigned idx, char *out, size_t cap);
void ft8_app_get_band_def(unsigned idx, uint64_t *out_hz, const char **out_label);

#endif /* FXP_FT8_APP_H */
