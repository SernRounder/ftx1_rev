#ifndef FTX1_CW_SKIMMER_H
#define FTX1_CW_SKIMMER_H

#include <stdint.h>
#include "cw_skimmer_tables.h"

/* Real-audio CW Skimmer 2.1 decoder adapted for FTX-1F DISPLAY (16 kHz PCM,
   effective passband <= 4 kHz, zero I/Q, max 8 simultaneously tracked channels). */

enum {
    CW_SKIMMER_IN_RATE = 16000,
    CW_SKIMMER_FS = 12000,
    CW_SKIMMER_HOP = 128,
    CW_SKIMMER_FFT_N = 1024,
    CW_SKIMMER_OVERLAP = 8,
    CW_SKIMMER_N_BINS = 384,       /* positive real bins 0..383 (0..4500 Hz) */
    CW_SKIMMER_LO_BIN = 13,        /* ~152 Hz (keeps >= 10-bin shape margin) */
    CW_SKIMMER_HI_BIN = 358,       /* ~4195 Hz (keeps >= 10-bin shape margin) */
    CW_SKIMMER_HIST_LEN = 16,
    CW_SKIMMER_WARMUP = 15,
    CW_SKIMMER_MAX_CH = 8,
    CW_SKIMMER_SEGMENTS = 3,
    CW_SKIMMER_COLUMNS = 52,
    CW_SKIMMER_OTHER_CHARS = 24,
    CW_SKIMMER_ENV_SLOTS = 38,
    CW_SKIMMER_MARK_MAX = 20,
    CW_SKIMMER_SPACE_MAX = 30,
    CW_SKIMMER_BLOCK_LEN = 25,
    CW_SKIMMER_BUF_LEN = 50,
    CW_SKIMMER_WFST_WIN = 26,
    CW_SKIMMER_MSG_CAP = 128,
    CW_SKIMMER_PENDING_FIRST = 64,
    CW_SKIMMER_PENDING_ELEMS = 32,
    CW_SKIMMER_TIME_SLOTS = 4,
    CW_TIME_UNSET = 0xfffeu,
    CW_TIME_UNKNOWN = 0xffffu,
};

struct cw_display_other {
    uint16_t hz;
    uint8_t wpm;
    uint8_t len;
    char text[CW_SKIMMER_OTHER_CHARS + 4];
};
_Static_assert(sizeof(struct cw_display_other) == 32, "other row naturally 4-byte aligned");

struct cw_display_snapshot {
    uint16_t primary_hz;
    uint16_t primary_wpm;
    uint16_t level;
    uint8_t main_count;
    uint8_t active_count;
    uint8_t other_count;
    uint8_t main_done;
    uint16_t main_time[CW_SKIMMER_SEGMENTS];
    uint32_t main_written[CW_SKIMMER_SEGMENTS];
    uint8_t main_len[CW_SKIMMER_SEGMENTS];
    uint8_t pad0;
    char main_text[CW_SKIMMER_SEGMENTS][CW_SKIMMER_COLUMNS + 1];
    uint8_t pad1;
    struct cw_display_other others[CW_SKIMMER_MAX_CH - 1];
};
_Static_assert(sizeof(struct cw_display_snapshot) == 416,
               "snapshot layout must have zero implicit padding and be 4-byte aligned");

struct cw_slide11 {
    float buf[22];
    int idx;
    float running;
    float last;
};

struct cw_slide51 {
    float buf[102];
    int idx;
    float running;
    float last;
};

struct cw_slide17 {
    float buf[34];
    int idx;
    float running;
    float last;
};

struct cw_slide111 {
    float buf[222];
    int idx;
    float running;
    float last;
};

struct cw_avg71 {
    float buf[71];
    float sum;
    int pos;
};

struct cw_avg9 {
    float buf[9];
    float sum;
    int pos;
};

struct cw_elem {
    int16_t length;
    int16_t cls_pad;
    int32_t timestamp;
    uint8_t weak;
    uint8_t cls;
    uint8_t rsv[2];
    float probs[5];
};

struct cw_pending_elem {
    int16_t length;
    uint8_t weak;
    uint8_t pad;
    int32_t timestamp;
};

struct cw_char {
    char ch;
    uint8_t word_type;
    uint8_t weak;
    uint8_t break_kind;
    float p_word;
    int32_t timestamp;
};

struct cw_matcher {
    int ibin;
    float ffrac;
    float fc;
    float f10;
    float f14;
    float snap[21];
};

struct cw_envelope {
    struct cw_avg71 avg71;
    struct cw_slide17 max17;
    struct cw_avg9 avg9;
    struct cw_slide111 min111;
    float amp[CW_SKIMMER_ENV_SLOTS];
    float raw_contrast[CW_SKIMMER_ENV_SLOTS];
    float despiked[CW_SKIMMER_ENV_SLOTS];
    float mean71[CW_SKIMMER_ENV_SLOTS];
    float base_thr[CW_SKIMMER_ENV_SLOTS];
    float dip_min_thr[CW_SKIMMER_ENV_SLOTS];
    float final_thr[CW_SKIMMER_ENV_SLOTS];
    uint8_t active[CW_SKIMMER_ENV_SLOTS];
};

struct cw_stats {
    float mu[5];
    float var[5];
    float cov[5][5];
    struct cw_elem batch[14];
    struct cw_pending_elem pending_first[CW_SKIMMER_PENDING_FIRST];
    uint8_t batch_len;
    uint8_t pending_len;
    uint8_t updated;
    uint8_t first_batch;
    uint8_t just_calibrated;
    uint8_t rsv[3];
};

struct cw_extractor {
    struct cw_stats stats;
    float m_prob[CW_SKIMMER_MARK_MAX + 1];
    float m_stay[CW_SKIMMER_MARK_MAX + 1];
    float m_leave[CW_SKIMMER_MARK_MAX + 1];
    int16_t m_anc[CW_SKIMMER_MARK_MAX + 1];
    float s_prob[CW_SKIMMER_SPACE_MAX + 1];
    float s_stay[CW_SKIMMER_SPACE_MAX + 1];
    float s_leave[CW_SKIMMER_SPACE_MAX + 1];
    int16_t s_anc[CW_SKIMMER_SPACE_MAX + 1];
    int16_t mark_back[CW_SKIMMER_BUF_LEN];
    int16_t space_back[CW_SKIMMER_BUF_LEN];
    uint8_t weak_buf[CW_SKIMMER_BUF_LEN];
    int16_t mark_ovf;
    int16_t space_ovf;
    uint8_t pos;
    uint8_t blocks;
    uint8_t flush_flag;
    uint8_t flushed;
    int32_t best_state;
};

struct cw_morse_dec {
    struct cw_elem pending[CW_SKIMMER_PENDING_ELEMS];
    uint8_t count;
};

struct cw_segmenter {
    float c_score[CW_WFST_CHAR_NODES];
    uint8_t c_len[CW_WFST_CHAR_NODES];
    float b_score[CW_WFST_BND_NODES];
    uint8_t b_len[CW_WFST_BND_NODES];
    uint8_t b_wt[CW_WFST_BND_NODES];
    struct cw_char window[CW_SKIMMER_WFST_WIN];
    uint8_t back_len[CW_SKIMMER_WFST_WIN];
    uint8_t back_wt[CW_SKIMMER_WFST_WIN];
    uint8_t win_len;
    uint8_t has_pending_repeat;
    uint8_t rep_len;
    uint8_t rep_wt;
    float emit[128];
};

struct cw_channel {
    uint8_t used;
    uint8_t state;           /* 0=initial, 1=decoding, 2=grace, 3=dead */
    uint8_t last_active;
    uint8_t is_preferred;
    uint8_t has_new_chars;
    uint8_t history_lag;
    uint8_t msg_count;
    uint8_t rsv;
    uint32_t id;
    int32_t timer;
    int32_t sig_cnt;
    int32_t last_char_frame;
    float noise_ema;
    float peak_spec;
    float p_on;
    float avg_sig_pow;
    struct cw_slide11 noise_max;
    struct cw_slide51 noise_min;
    struct cw_matcher matcher;
    struct cw_envelope envelope;
    struct cw_extractor extractor;
    struct cw_morse_dec decoder;
    struct cw_segmenter segmenter;
    struct cw_char msg_chars[CW_SKIMMER_MSG_CAP];
    uint32_t msg_drop_cols;
    int32_t seg_end_ts[CW_SKIMMER_TIME_SLOTS];
    uint16_t seg_end_time[CW_SKIMMER_TIME_SLOTS];
    uint8_t seg_end_count;
    uint8_t seg_end_write;
    uint8_t rsv_end[2];
};

struct cw_skimmer {
    /* DSP frontend tables and buffers */
    float win_half[CW_SKIMMER_FFT_N / 2 + 1];
    float ring[CW_SKIMMER_FFT_N];
    float resamp_hist[CW_RESAMP_TAPS];
    float spec_hist[CW_SKIMMER_HIST_LEN][CW_SKIMMER_N_BINS];
    float avg_spec[CW_SKIMMER_N_BINS];
    float peak_ratio[CW_SKIMMER_N_BINS];
    uint8_t detected[CW_SKIMMER_N_BINS];
    uint8_t birdie_mask[CW_SKIMMER_N_BINS];
    /* Shared WFST step scratch to avoid duplicating 3 KiB x 8 per channel */
    float wfst_tmp_sc[CW_WFST_CHAR_NODES];
    uint8_t wfst_tmp_len[CW_WFST_CHAR_NODES];

    uint32_t ring_pos;
    uint32_t hop_fill;
    uint32_t resamp_phase;
    uint32_t raw_frames;
    int32_t frame_cnt;
    uint32_t next_id;
    uint32_t preferred_hz;
    uint32_t primary_id;
    uint8_t need_time;
    uint8_t rsv[1];
    uint16_t level;

    struct cw_channel ch[CW_SKIMMER_MAX_CH];
};

#ifdef CW_SKIMMER_HOST
#define cw_skimmer_init cw_skimmer_init_vfp
#define cw_skimmer_discontinuity cw_skimmer_discontinuity_vfp
#define cw_skimmer_set_preferred cw_skimmer_set_preferred_vfp
#define cw_skimmer_feed cw_skimmer_feed_vfp
#endif

void cw_skimmer_init(struct cw_skimmer *sk);
void cw_skimmer_discontinuity(struct cw_skimmer *sk);
void cw_skimmer_set_preferred(struct cw_skimmer *sk, unsigned preferred_hz);
void cw_skimmer_feed(struct cw_skimmer *sk, const int16_t *pcm, unsigned count,
                     struct cw_display_snapshot *out_snap);

#ifdef CW_SKIMMER_HOST
/* Exposed math helpers for host unit tests */
float cw_test_expf(float x);
float cw_test_logf(float x);
float cw_test_tanhf(float x);
float cw_test_sinf(float x);
float cw_test_cosf(float x);
#endif

#endif
