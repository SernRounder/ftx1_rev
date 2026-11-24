#ifndef SSTV_ROBOT36_H
#define SSTV_ROBOT36_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SSTV_R36_SAMPLE_RATE      = 16000u,
    SSTV_R36_WIDTH            = 320u,
    SSTV_R36_HEIGHT           = 240u,
    SSTV_M2_HEIGHT            = 256u,
    SSTV_R36_TX_BLOCK_SAMPLES = 800u,
    SSTV_R36_FIR_RING         = 64u,
    SSTV_R36_HIST_LEN         = 4096u
};

/* Callback line/frame status flags (bitmask) */
enum {
    SSTV_R36_FLAG_SYNC_OK       = (1u << 0),
    SSTV_R36_FLAG_RESYNCED      = (1u << 1),
    SSTV_R36_FLAG_FRAME_DONE    = (1u << 2),
    SSTV_R36_FLAG_FRAME_PARTIAL = (1u << 3),
    SSTV_R36_FLAG_BAD_VIS       = (1u << 4),
    SSTV_R36_FLAG_FRAME_START   = (1u << 5),
    SSTV_R36_FLAG_LATE_LOCK     = (1u << 6),
    SSTV_R36_FLAG_FRAME_BAD_VIS = SSTV_R36_FLAG_BAD_VIS
};

enum sstv_r36_rx_phase {
    RX_STATE_HUNT_LEADER,
    RX_STATE_BREAK_OR_START,
    RX_STATE_LEADER2,
    RX_STATE_VIS,
    RX_STATE_SYNC0,
    RX_STATE_DECODE,
    RX_STATE_RESYNC_LINE
};

enum { SSTV_R36_VIS_CODE = 8, SSTV_M2_VIS_CODE = 40, SSTV_VIS_NONE = 254, SSTV_VIS_INVALID = 255 };

/* Return codes for sstv_r36_rx_feed */
enum {
    SSTV_R36_RX_OK           = 0,
    SSTV_R36_RX_FRAME_ACTIVE = 1,
    SSTV_R36_RX_ERR_ARG      = -1
};

/*
 * RX line callback:
 * - line_idx: the zero-based row when emitting RGB pixel data.
 * - rgb888:   320 * 3 bytes (R, G, B), or NULL for a frame event without pixels.
 * - flags:    Bitmask of SSTV_R36_FLAG_*.
 */
typedef void (*sstv_r36_line_cb_t)(uint16_t line_idx,
                                   const uint8_t *rgb888,
                                   uint32_t flags,
                                   void *user);

/*
 * TX row fetch callback:
 * - row_idx:    0..239 (requested sequentially in pairs 2k, 2k+1).
 * - rgb888_out: caller fills 320 * 3 bytes (R, G, B).
 * - Return 0 on success, non-zero to abort synthesis cleanly.
 */
typedef int (*sstv_r36_row_cb_t)(uint16_t row_idx,
                                 uint8_t *rgb888_out,
                                 void *user);

typedef struct sstv_r36_rx {
    sstv_r36_line_cb_t on_line;
    void *user;

    /* Stream sequence & ring buffer tracking */
    uint64_t expected_seq;
    uint64_t ring_head_seq;    /* Next center sample_seq to write into freq_ring */
    uint8_t  seq_valid;
    uint8_t  fir_valid;        /* Count of contiguous pre-FIR samples (0..63) */
    uint8_t  fir_pos;          /* Next write index into fir_hist ring */
    uint8_t  vis_code;         /* Last VIS result, including other valid modes. */

    /* 63-tap analytic BPF FIR + conjugate-product discriminator */
    int16_t  fir_hist[SSTV_R36_FIR_RING];
    int32_t  prev_i;
    int32_t  prev_q;
    uint32_t env_lpf;          /* Smoothed presence power (32 times Q4) */

    /* Running boxcar sums over freq_ring for noise-resilient tone detection */
    int32_t sum16;
    int32_t sum64;
    int16_t freq_ring[SSTV_R36_HIST_LEN]; /* Signed Q2 Hz. */

    /* Header / VIS / Resync state machine */
    uint8_t  state;
    uint8_t  missed_syncs;
    uint8_t  need_resync_flag;
    uint8_t  align_sep_parity;
    uint8_t  have_even;
    uint8_t  have_last_cb;
    uint8_t  have_last_cr;
    uint8_t  leader_drop_cnt;
    uint16_t leader_q2;        /* Acquisition candidate in quarter-Hz units */
    int16_t  df_q2;            /* AFC carrier offset in quarter-Hz units */
    uint32_t tone_run;
    int32_t  tone_sum;         /* Accumulator for leader mean */
    uint64_t state_start_seq;
    uint64_t vis_t0_seq;
    uint64_t resync_min_seq;
    uint64_t hunt_sync_seq;
    int16_t  hunt_sync_q2;
    uint8_t  hunt_matches;
    uint8_t  hunt_parity;
    uint8_t  late_lock;
    uint8_t  mode;            /* VIS code of the active image. */

    /* Scanline sync PLL & framing */
    uint64_t anchor_seq;       /* Integer sample_seq of current line sync_end */
    int32_t  anchor_frac_q12;  /* Fractional sub-sample offset [0, 4096) */
    int32_t  line_period_q12;  /* Nominal 2400 << 12 = 9830400, tracks +/-5000 ppm */
    uint16_t line_idx;         /* Current line being decoded (0..239) */
    uint16_t lines_emitted;    /* Emitted lines in active frame */

    /* Line-pair chroma buffers */
    uint8_t  even_y[SSTV_R36_WIDTH];
    uint8_t  even_cr[SSTV_R36_WIDTH];
    uint8_t  last_cb[SSTV_R36_WIDTH];
    uint8_t  last_cr[SSTV_R36_WIDTH];
    uint8_t  odd_y[SSTV_R36_WIDTH];
    uint8_t  odd_cb[SSTV_R36_WIDTH];
    uint8_t  rgb_out[SSTV_R36_WIDTH * 3u];
} sstv_r36_rx_t;

typedef struct sstv_r36_tx {
    sstv_r36_row_cb_t fetch_row;
    void *user;

    uint32_t phase;            /* Q32 phase accumulator */
    uint32_t phase_inc;        /* Current fixed-tone Q32 increment */
    uint32_t sample_total;     /* Total samples emitted so far */
    uint32_t seg_pos;          /* Sample index within current segment */
    uint32_t seg_len;          /* Total samples in current segment */
    uint16_t line_idx;         /* Current line 0..239 */
    uint8_t  stage;            /* TX state machine stage */
    uint8_t  vis_step;         /* 0..9 */
    uint8_t  aborted;
    uint8_t  pair_loaded;

    uint8_t  y_even[SSTV_R36_WIDTH];
    uint8_t  y_odd[SSTV_R36_WIDTH];
    uint8_t  cr[SSTV_R36_WIDTH];
    uint8_t  cb[SSTV_R36_WIDTH];
    uint8_t  row_tmp[SSTV_R36_WIDTH * 3u];
} sstv_r36_tx_t;

void   sstv_r36_rx_init(sstv_r36_rx_t *ctx, sstv_r36_line_cb_t on_line, void *user);
int    sstv_r36_rx_feed(sstv_r36_rx_t *ctx, const int16_t *pcm16, size_t n_samples, uint64_t sample_seq);
void   sstv_r36_rx_flush(sstv_r36_rx_t *ctx);

void   sstv_r36_tx_init(sstv_r36_tx_t *ctx, sstv_r36_row_cb_t fetch_row, void *user);
size_t sstv_r36_tx_pull(sstv_r36_tx_t *ctx, int16_t *pcm16_out, size_t max_samples);

/* BT.601 / RGB565 conversion helpers (no allocations, portable integer C) */
void sstv_r36_rgb888_to_rgb565(const uint8_t *rgb888, uint16_t *rgb565_out, size_t n_pixels);
void sstv_r36_rgb565_to_rgb888(const uint16_t *rgb565, uint8_t *rgb888_out, size_t n_pixels);

#ifdef __cplusplus
}
#endif

#endif /* SSTV_ROBOT36_H */
