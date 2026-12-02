#ifndef FXP_CW_APP_H
#define FXP_CW_APP_H

#ifndef CW_SKIMMER_HOST
#define CW_SKIMMER_HOST 1
#endif

#include "../../include/fxp_sdk.h"
#include "../../sdk_rt/fxp_sdk_rt.h"
#include "../../sdk_lib/fxp_tlsf.h"
#include "../../../patch/payload/cw_skimmer.h"

#define CW_APP_MAGIC       0x43573231u /* "CW21" */
#define CW_CFG_SCHEMA_VER  2u

#define CW_DATA_DIR        "I:\\FTX-1\\PLUGINS\\DATA\\cwskim"
#define CW_CFG_PATH        "I:\\FTX-1\\PLUGINS\\DATA\\cwskim\\config.bin"
#define CW_CFG_TMP_PATH    "I:\\FTX-1\\PLUGINS\\DATA\\cwskim\\config.tmp"
#define CW_LOG_PATH        "I:\\FTX-1\\PLUGINS\\DATA\\cwskim\\cw_log.txt"

enum {
    CW_AUD_STACK_BYTES = 8u * 1024u,
    CW_DEC_STACK_BYTES = 24u * 1024u,
    CW_RX_RING_CAP     = 16384u,
    CW_RX_RING_MASK    = CW_RX_RING_CAP - 1u,

    CW_AUD_FLG_RX      = 1u << 0,
    CW_AUD_FLG_TX      = 1u << 1,
    CW_AUD_FLG_STOP    = 1u << 2,

    CW_DEC_FLG_DATA    = 1u << 0,
    CW_DEC_FLG_RESET   = 1u << 1,
    CW_DEC_FLG_STOP    = 1u << 2,
};

enum cw_view_mode {
    CW_VIEW_DUAL  = 0, /* Left vertical RF waterfall + Right compact AF waterfall */
    CW_VIEW_RF    = 1, /* Full-width vertical RF waterfall + RF spectrum + CH rail */
    CW_VIEW_COUNT = 2,
};

enum {
    CW_RF_SPAN_COUNT = 5, /* 5k, 10k, 20k, 50k, 100k */
};

enum cw_focus_id {
    CW_FOC_VIEW = 0,
    CW_FOC_SPAN,
    CW_FOC_SNAP,
    CW_FOC_GAIN,
    CW_FOC_CH1,
    CW_FOC_CH2,
    CW_FOC_CH3,
    CW_FOC_CH4,
    CW_FOC_TX_WPM,
    CW_FOC_TX_TONE,
    CW_FOC_TX_CQ,
    CW_FOC_TX_599,
    CW_FOC_TX_73,
    CW_FOC_TX_BOX,
    CW_FOC_SK_BACK,
    CW_FOC_SK_QSY,
    CW_FOC_SK_HOLD,
    CW_FOC_SK_CLEAR,
    CW_FOC_SK_SEND,
    CW_FOC_SK_SAVE,
    CW_FOC_COUNT
};

enum {
    CW_BODY_Y          = FXP_BODY_Y, /* 36 */
    CW_BODY_H          = FXP_BODY_H, /* 396 */

    /* Legacy AF fallback column geometry (total 319 px) */
    AXIS_W             = 39,
    WF_X               = 39,
    WF_W               = 198,
    SPEC_X             = 238,
    SPEC_W             = 44,
    GUTTER_X           = 282,
    GUTTER_W           = 37,
    DIV_X              = 319,
    WF_TOP             = 22,
    WF_BOT             = 391,
    WF_H               = (WF_BOT - WF_TOP + 1), /* 370 */
    WF_BINS            = 256,

    /* Merged AF split geometry (top 0-3kHz, middle zero-beat, bottom 3x zoom) */
    AF_TOP_Y           = 22,
    AF_TOP_H           = 174, /* 22..195 */
    AF_ZB_Y            = 196,
    AF_ZB_H            = 20,  /* 196..215 */
    AF_BOT_Y           = 216,
    AF_BOT_H           = 176, /* 216..391 */
    AF_ZOOM_HALF_HZ    = 500, /* +-500 Hz = 1000 Hz (3x zoom vs 3000 Hz) */

    /* Full-width RF view geometry (47 + 200 + 1 + 54 + 17 = 319) */
    RF_AXIS_X          = 0,
    RF_AXIS_W          = 47,
    RF_WF_X            = 47,
    RF_WF_W            = 200,
    RF_SPEC_X          = 248,
    RF_SPEC_W          = 54,
    RF_RAIL_X          = 302,
    RF_RAIL_W          = 17,

    /* DUAL view geometry (38 + 108 + 1 + 24 + 3 + 92 + 1 + 24 + 28 = 319) */
    DUAL_RF_AXIS_X     = 0,
    DUAL_RF_AXIS_W     = 38,
    DUAL_RF_WF_X       = 38,
    DUAL_RF_WF_W       = 108,
    DUAL_RF_SPEC_X     = 147,
    DUAL_RF_SPEC_W     = 24,
    DUAL_SEP_X         = 171,
    DUAL_SEP_W         = 3,
    DUAL_AF_WF_X       = 174,
    DUAL_AF_WF_W       = 92,
    DUAL_AF_SPEC_X     = 267,
    DUAL_AF_SPEC_W     = 24,
    DUAL_AF_GUT_X      = 291,
    DUAL_AF_GUT_W      = 28,

    RIGHT_X            = 321,
    RIGHT_W            = (FXP_SCREEN_W - RIGHT_X), /* 479 */
    CARD_X             = 325,
    CARD_W             = 471,
    CARD_H             = 76,
    CARD_STEP          = 78,
    TX_CARD_Y          = 314,
    TX_CARD_H          = 80,
    TX_BOX_X           = 333,
    TX_BOX_Y           = 338,
    TX_BOX_W           = 455,
    TX_BOX_H           = 50,

    TX_MAX_CHARS       = 44,
    TX_VISIBLE_COLS    = 26,
    MAX_SLOTS          = 4,
    TEXT_CAP           = 160,
    HIST_COLS          = 25,
    LIVE_COLS          = 27,

    PAUSE_ON_OVERFLOW_MS = 2500u,
    MARQUEE_STEP_MS      = 220u,
    SLOT_STALE_MS        = 45000u,
};

enum {
    CW_TX_IDLE     = 0,
    CW_TX_HW_CW    = 1,
    CW_TX_STREAM   = 2,
    CW_TX_DRAINING = 3,
};

enum {
    TX_SEG_LEAD  = 0,
    TX_SEG_MARK  = 1,
    TX_SEG_INTRA = 2,
    TX_SEG_CHAR  = 3,
    TX_SEG_WORD  = 4,
    TX_SEG_TAIL  = 5,
};

struct cw_config {
    uint32_t magic;
    uint16_t tx_tone_hz;
    uint8_t  tx_wpm_idx;
    uint8_t  tx_follow_ch;
    uint8_t  gain_mode;
    uint8_t  view_mode;      /* enum cw_view_mode (default CW_VIEW_DUAL) */
    uint8_t  rf_span_idx;    /* 0..4 => 5k, 10k, 20k, 50k, 100k */
    uint8_t  rf_snap;        /* 0/1 peak snap on RF touch */
    char     tx_text[TX_MAX_CHARS + 1];
};

struct cw_ui_slot {
    uint32_t ch_id;
    uint32_t last_drop_cols;
    uint32_t last_update_ms;
    uint32_t pause_until_ms;
    uint32_t last_scroll_ms;
    uint16_t hz;
    uint8_t  wpm;
    uint8_t  active;
    uint8_t  live_key;
    uint8_t  rtc_h;
    uint8_t  rtc_m;
    uint8_t  rtc_s;
    uint8_t  has_rtc;
    uint8_t  text_len;
    uint8_t  split_pos;
    uint8_t  scroll_off;
    char     text[TEXT_CAP];
};

struct cw_app {
    const struct fxp_v2_ctx *k;
    struct fxp_tlsf_pool     fast_pool;
    struct fxp_tlsf_pool     bulk_pool;
    uint8_t                  has_fast_pool;
    uint8_t                  has_scope;
    uint8_t                  view_mode;
    uint8_t                  rf_span_idx;
    uint8_t                  rf_snap;
    uint8_t                  apf_on;
    uint16_t                 filter_hz;

    uint8_t                  cat_init_done;
    uint8_t                  orig_scope_valid;
    uint8_t                  orig_scope_span;
    uint8_t                  orig_scope_mode;

    int                      aud_flg;
    int                      dec_flg;
    int                      state_sem;
    int                      aud_task;
    int                      dec_task;
    volatile int             stop_req;
    uint8_t                  running;
    volatile uint8_t         ui_dirty;

    struct cw_config         cfg;
    struct cw_skimmer       *sk;
    struct cw_ui_slot        slots[MAX_SLOTS];

    int16_t                 *rx_ring;
    volatile uint32_t        rx_wr;
    volatile uint32_t        rx_rd;
    int16_t                  aud_rx_tmp[1024];
    int16_t                  dec_rx_tmp[512];
    int16_t                  tx_pcm_tmp[512];

    /* Audio FFT waterfall */
    uint8_t                 *wf_ring;
    uint16_t                 wf_lut[256];
    uint8_t                  spec_live[WF_BINS];
    uint8_t                  bin_lo[WF_H];
    uint8_t                  bin_hi[WF_H];
    uint8_t                  bin_fr_q8[WF_H];
    uint32_t                 wf_head;
    volatile uint32_t        rx_frames;

    /* Vertical RF waterfall (from MAIN/SDR via k->scope) */
    uint8_t                 *rf_wf_ring; /* RF_WF_W * WF_H column-major */
    uint8_t                  rf_spec_live[WF_H];
    uint32_t                 rf_wf_head;
    volatile uint32_t        rf_frames;
    uint64_t                 rf_last_vfo_hz;
    struct fxp_scope_frame   scope_tmp;  /* off-stack scratch (836 B) */

    volatile uint8_t         hold;
    volatile uint8_t         gain_mode;
    volatile uint8_t         reset_req;
    volatile uint16_t        pref_hz_req;
    volatile uint8_t         pref_hz_dirty;

    uint16_t                 rx_peak;
    volatile uint8_t         af_smooth_px;
    uint8_t                  af_peak_px;
    uint8_t                  key_glow[MAX_SLOTS];
    uint8_t                  snr_px[MAX_SLOTS];

    float                    tx_phase_rad;
    uint32_t                 tx_start_ms;
    uint32_t                 tx_wait_until_ms;
    uint32_t                 tx_el_pos;
    uint32_t                 tx_el_len;
    volatile uint32_t        tx_done_samples;
    uint32_t                 tx_total_samples;
    uint16_t                 tx_active_hz;
    volatile uint8_t         tx_state;
    uint8_t                  tx_seg;
    volatile uint8_t         tx_char_idx;
    uint8_t                  tx_pat_idx;
    uint8_t                  tx_total_chars;
    volatile uint8_t         tx_stream_done;
    uint8_t                  hw_cw_ever_used;
    char                     tx_send_buf[TX_MAX_CHARS + 1];

    uint64_t                 last_vfo_hz;
    uint16_t                 last_pitch_hz;
    uint8_t                  last_mode;
    uint8_t                  selected_slot;

    /* SUB dial focus cycling state */
    uint8_t                  focus_id;      /* enum cw_focus_id */
    uint8_t                  kb_focus_idx;  /* 0..52 inside keyboard modal */

    uint32_t                 last_draw_ms;
    uint32_t                 last_anim_ms;
    uint32_t                 last_tx_draw_ms;

    uint8_t                  kb_open;
    char                     kb_buf[TX_MAX_CHARS + 1];

    char                     toast_msg[48];
    uint32_t                 toast_until_ms;
};

extern const struct fxp_v2_ctx *K;
extern struct cw_app *S;

/* ---- cw_skimmer_app.c helpers ---- */
uint16_t    cw_morse_code_of(char c);
void        cw_sanitize_text(char *dst, const char *src, size_t cap);
uint16_t    cw_app_current_tx_hz(void);
uint32_t    cw_app_current_tx_wpm(void);
uint32_t    cw_app_rf_span_hz(uint8_t span_idx);
const char *cw_app_rf_span_label(uint8_t span_idx);
void        cw_app_set_view_mode(uint8_t mode);
void        cw_app_cycle_view_mode(void);
void        cw_app_set_rf_span_idx(uint8_t idx, int show_toast);
void        cw_app_step_rf_span(int delta);
void        cw_app_toggle_rf_snap(void);
void        cw_app_step_filter_bw(int delta);
void        cw_app_toggle_apf(void);
void        cw_app_rf_qsy_at_row(int row);
void        cw_app_zerobeat_qsy(void);
int         cw_app_zerobeat_delta_hz(int *out_has_sig);
void        cw_app_set_macro_cq(void);
void        cw_app_toast(const char *msg, uint32_t duration_ms);
void        cw_app_request_discontinuity(void);
void        cw_app_request_preferred_hz(uint16_t hz);
void        cw_app_handle_qsy(void);
void        cw_app_handle_hold(void);
void        cw_app_handle_clear(void);
void        cw_app_handle_send(void);
void        cw_app_abort_tx(int show_toast);
void        cw_app_handle_save_txt(void);

/* ---- cw_ui.c ---- */
void cw_ui_init_tables(struct cw_app *app);
void cw_ui_draw_frame(struct cw_app *app);
void cw_ui_open_kb(void);
void cw_ui_handle_touch(uint8_t act, int x, int y);
void cw_ui_focus_step(int delta);
void cw_ui_focus_activate(void);

#endif /* FXP_CW_APP_H */
