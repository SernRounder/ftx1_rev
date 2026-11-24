#ifndef FTX1_CW_DECODE_H
#define FTX1_CW_DECODE_H

#include <stdint.h>

enum {
    CW_RATE = 16000, CW_DECIMATION = 4, CW_WINDOW = 240, CW_HOP = 20, CW_RUNS = 32,
    CW_SEGMENTS = 3, CW_COLUMNS = 52,
    /* Tone search grid shared by the decoder and its diagnostics. */
    FIRST_HZ = 300, HZ_STEP = 25, TONES = 33,
};
#ifdef CW_VFP
enum { CW_REPLAY_HOPS = 40, CW_AUDIO = CW_WINDOW + CW_REPLAY_HOPS * CW_HOP };
#else
enum { CW_AUDIO = CW_WINDOW };
#endif

struct cw_run {
    uint16_t ticks;
    uint8_t mark;
};

#ifdef CW_VFP
typedef double cw_power;
typedef double cw_sample;
#else
typedef uint64_t cw_power;
typedef int32_t cw_sample;
#endif

struct cw_decoder {
    cw_sample audio[CW_AUDIO];
    struct cw_run runs[CW_RUNS];
    unsigned cursor, fill, hop, scans, decimation;
    int input_sum;
    cw_power bins[TONES], peak, noise;
    unsigned tone, strongest, mark, started, ticks, mark_age, locked;
    unsigned level;
#ifdef CW_VFP
    unsigned replayed; /* Cleared only by cw_reset, at the start of a session. */
#endif
    int key_score;
    unsigned candidate, votes, weak;
    unsigned run_count, run_write, marks, timing, unit, gap_unit;
    unsigned letter, length, pending_space, gap_done;
    unsigned text_row, text_count, new_segment;
    unsigned text_length[CW_SEGMENTS];
    char text[CW_SEGMENTS][CW_COLUMNS + 1];
    unsigned text_written[CW_SEGMENTS], text_done;
};

void cw_reset(struct cw_decoder *);
void cw_discontinuity(struct cw_decoder *);
void cw_feed(struct cw_decoder *, const int16_t *, unsigned);
unsigned cw_wpm(const struct cw_decoder *);
/* Frequency of the tracked tone (nearest 25 Hz bin), frequency of the raw
   strongest bin, and the envelope peak, for the dock diagnostics row. */
unsigned cw_tone_hz(const struct cw_decoder *);
unsigned cw_strongest_hz(const struct cw_decoder *);
unsigned cw_level(const struct cw_decoder *);

#endif
