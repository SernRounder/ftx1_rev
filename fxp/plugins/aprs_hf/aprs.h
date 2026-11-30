#ifndef FXP_APRS_H
#define FXP_APRS_H

#include "../../include/fxp_sdk.h"
#include "../../sdk_rt/fxp_sdk_rt.h"

enum {
    APRS_RATE = 16000,
    APRS_BAUD = 300,
    APRS_MARK = 1600,
    APRS_SPACE = 1800,
    APRS_MAX_INFO = 256,
    APRS_MAX_FRAME = 7 * 10 + 2 + APRS_MAX_INFO + 2,
    APRS_MAX_LINE = 10 * 11 + 2 + APRS_MAX_INFO + 1,
    APRS_TX_TEXT = 67,
    APRS_CALL_SIZE = 10,
    APRS_WINDOW = 48,
    APRS_DECODERS = 5,
    APRS_TX_BITS = (7 * 2 + 2 + 2 + APRS_TX_TEXT + 11) * 10 + 256,
    APRS_TX_BLOCK = 800,
    APRS_RX_BLOCK = 2000,
    APRS_HISTORY = 24,
    APRS_ROWS = 8,
};

enum aprs_kind { APRS_STATUS, APRS_MESSAGE, APRS_POSITION };

struct aprs_draft {
    char source[APRS_CALL_SIZE];
    char target[APRS_CALL_SIZE];
    char latitude[9];
    char longitude[10];
    char text[APRS_TX_TEXT + 1];
    enum aprs_kind kind;
};

struct aprs_packet {
    char line[APRS_MAX_LINE];
    char source[APRS_CALL_SIZE];
    char detail[90];
    const char *kind;
};

int aprs_call_valid(const char *call);
int aprs_parse(const uint8_t *frame, size_t size, struct aprs_packet *out);
size_t aprs_build(const struct aprs_draft *draft, uint8_t *frame, const char **error);
uint16_t aprs_fcs(const uint8_t *data, size_t size);

struct aprs_hdlc {
    uint8_t frame[APRS_MAX_FRAME];
    uint16_t bytes;
    uint8_t shift, pending, seen, ones, bits, octet, receiving;
};

struct aprs_filter {
    uint32_t phase, step;
    int32_t i_sum, q_sum;
    int16_t i_hist[APRS_WINDOW], q_hist[APRS_WINDOW];
};

struct aprs_demod {
    struct aprs_filter tone[2];
    struct aprs_hdlc hdlc;
    int32_t clock;
    uint8_t previous, polarity, synchronized;
};

typedef void (*aprs_frame_fn)(const uint8_t *, size_t, void *);

struct aprs_rx {
    struct aprs_demod demod[APRS_DECODERS];
    aprs_frame_fn frame;
    void *user;
    unsigned cursor, warmup, busy_run, busy_hold;
    uint32_t power;
    uint32_t power_history[APRS_WINDOW];
};

struct aprs_tx {
    uint8_t bits[APRS_TX_BITS];
    unsigned count, bit, clock, tone;
    uint32_t phase;
};

void aprs_rx_reset(struct aprs_rx *rx, aprs_frame_fn frame, void *user);
void aprs_rx_feed(struct aprs_rx *rx, const int16_t *pcm, size_t size);
int aprs_rx_busy(const struct aprs_rx *rx);
int aprs_tx_prepare(struct aprs_tx *tx, const uint8_t *frame, size_t size);
size_t aprs_tx_pull(struct aprs_tx *tx, int16_t *pcm, size_t size);

enum aprs_page { PAGE_MONITOR, PAGE_SETUP, PAGE_DETAIL, PAGE_COMPOSE, PAGE_KEYBOARD, PAGE_PREVIEW };
enum aprs_edit { EDIT_CALL, EDIT_TARGET, EDIT_LAT, EDIT_LON, EDIT_TEXT };
enum aprs_tx_state { TX_IDLE, TX_WAIT_CLEAR, TX_WAIT_PTT, TX_SENDING, TX_DRAIN, TX_STOPPING };

struct aprs_row {
    struct aprs_packet packet;
    char time[9];
};

struct aprs_app {
    const struct fxp_v2_ctx *k;
    struct aprs_rx rx;
    struct aprs_tx tx;
    struct fxp_radio_state radio;
    struct aprs_draft draft;
    struct aprs_row rows[APRS_HISTORY], detail;
    struct aprs_packet preview;
    char edit[APRS_TX_TEXT + 1];
    uint8_t recent[APRS_MAX_FRAME], tx_frame[APRS_MAX_FRAME];
    int16_t pcm_rx[APRS_RX_BLOCK], pcm_tx[APRS_TX_BLOCK];
    uint32_t received, recent_ms, next_sample, now, draw_ms, radio_ms;
    uint32_t tx_at, clear_at, wait_ms, tx_lease_ms, underruns, random;
    uint32_t last_audio_ms;
    uint64_t tx_hz;
    size_t recent_len, tx_len, tx_pending, tx_written;
    unsigned next_row, row_count, scroll;
    uint8_t page, edit_field, caps, dirty, done;
    uint8_t tx_state, tx_mode, touch_down, rx_seen, clear_seen, audio_seen;
    int16_t touch_x, touch_y;
    const char *status;
};

void aprs_status(struct aprs_app *s, const char *text);
void aprs_set_preset(struct aprs_app *s, unsigned preset);
void aprs_preview(struct aprs_app *s);
void aprs_queue(struct aprs_app *s);
void aprs_back(struct aprs_app *s);
void aprs_draw(struct aprs_app *s);
void aprs_touch(struct aprs_app *s, int x, int y);
void aprs_scroll(struct aprs_app *s, int delta);

#endif
