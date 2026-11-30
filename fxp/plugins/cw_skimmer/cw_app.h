#ifndef FXP_CW_APP_H
#define FXP_CW_APP_H

#ifndef CW_SKIMMER_HOST
#define CW_SKIMMER_HOST 1
#endif

#include "../../include/fxp_sdk.h"
#include "../../sdk_rt/fxp_sdk_rt.h"
#include "../../sdk_lib/fxp_tlsf.h"
#include "../../../patch/payload/cw_skimmer.h"

#define CW_APP_MAGIC       0x43573230u /* "CW20" */
#define CW_CFG_SCHEMA_VER  1u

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

enum {
    CW_BODY_Y          = FXP_BODY_Y, /* 36 */
    CW_BODY_H          = FXP_BODY_H, /* 396 */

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
    uint8_t  reserved[3];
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

    uint8_t                 *wf_ring;
    uint16_t                 wf_lut[256];
    uint8_t                  spec_live[WF_BINS];
    uint8_t                  bin_lo[WF_H];
    uint8_t                  bin_hi[WF_H];
    uint8_t                  bin_fr_q8[WF_H];
    uint32_t                 wf_head;
    volatile uint32_t        rx_frames;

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
uint16_t cw_morse_code_of(char c);
void     cw_sanitize_text(char *dst, const char *src, size_t cap);
uint16_t cw_app_current_tx_hz(void);
uint32_t cw_app_current_tx_wpm(void);
void     cw_app_set_macro_cq(void);
void     cw_app_toast(const char *msg, uint32_t duration_ms);
void     cw_app_request_discontinuity(void);
void     cw_app_request_preferred_hz(uint16_t hz);
void     cw_app_handle_qsy(void);
void     cw_app_handle_hold(void);
void     cw_app_handle_clear(void);
void     cw_app_handle_send(void);
void     cw_app_abort_tx(int show_toast);
void     cw_app_handle_save_txt(void);

/* ---- cw_ui.c ---- */
void cw_ui_init_tables(struct cw_app *app);
void cw_ui_draw_frame(struct cw_app *app);
void cw_ui_open_kb(void);
void cw_ui_handle_touch(uint8_t act, int x, int y);

#endif /* FXP_CW_APP_H */
