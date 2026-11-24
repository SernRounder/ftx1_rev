/* CW decode SD plugin (CW.BIN). Loaded by the resident mode-plugin shell
   into the 32 KiB slot; PCM arrives through the host ring and the panel is
   painted on Layer 5. The resident side (ft8_menu.c) draws the BACK key and
   the loading fallback, so nothing here touches the title row. */

#include <stdint.h>
#include <stddef.h>
#include "mode_plugin.h"
#include "ft8_arm_api.h"
#include "cw_decode.h"
#include "cw_plugin_ui.h"

#define STOCK(offset, type) ((type)(0x60400000u + (offset)))
#define LOAD(p) __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define STORE(p, v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)

typedef unsigned (*clock_fn)(void);
typedef void (*rtc_fn)(uint8_t *);
typedef void (*fill_fn)(void *, unsigned, unsigned, unsigned, unsigned, unsigned);
typedef void (*text_fn)(void *, const uint16_t *, unsigned, unsigned, unsigned,
                        unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned);

enum { CW_LOWER = 2, CW_UPPER = 3, MAX_PCM = FT8_FRAME_MAX_SAMPLES, CW_SCROLL_US = 500000 };
enum { CW_LIVE_CHARS = CW_TEXT_CHARS - 1, CW_TIME_UNKNOWN = 0xffff };
#define UI ((const volatile uint8_t *)0x60935bb4u)

/* Everything lives in the host scratch arena; open() zeroes it. */
struct cw_state {
    struct cw_decoder decoder;
    unsigned revision;          /* odd while receive() mutates the ring */
    unsigned receiver;          /* receiver() fingerprint, 0 when not tuned */
    unsigned rx_frames, frame_words, rx_peak;
    uint32_t expected;
    unsigned have_expected;
    unsigned last_us, last_scroll_us, scroll;
    uint16_t ended_at[CW_SEGMENTS];
};

static struct cw_state *state;

static void cw_plugin_open(void *scratch, unsigned bytes);
static void cw_plugin_receive(const int16_t *pcm, unsigned count, uint32_t first);
static void cw_plugin_draw(uint16_t *frame, unsigned stride);
static void cw_plugin_close(void);

__attribute__((section(".mode_rx_api"), used))
const struct mode_rx_plugin cw_plugin = {
    cw_plugin_open, cw_plugin_receive, cw_plugin_draw, cw_plugin_close,
};

/* Stock common status mirrors the resident panel's receiver gate: TX, band
   layout and VFO mode decide whether the plugin may decode. */
static unsigned receiver(void)
{
    if (UI[0x1f] & 0x22)
        return 0;
    const unsigned layout = *(const volatile uint8_t *)0x60939947u;
    const unsigned side = STOCK(0x25838, unsigned (*)(unsigned, unsigned))(layout, UI[0xa4] >> 7);
    if (side > 1)
        return 0;
    const volatile uint8_t *const vfo = UI + side * 0x4c;
    const unsigned mode = vfo[0xa3] & 0x1f;
    if (mode != CW_LOWER && mode != CW_UPPER)
        return 0;
    if (UI[0] != 0x20)
        return 0;
    unsigned key = (((side << 5) | mode) << 8) | vfo[0xdd];
    for (unsigned i = 0xa8; i < 0xad; ++i)
        key = (key * 16777619u) ^ vfo[i];
    return key ? key : 1;
}

static void cw_plugin_open(void *scratch, unsigned bytes)
{
    (void)bytes;
    unsigned char *p = scratch;
    for (unsigned i = 0; i < sizeof(struct cw_state); ++i)
        p[i] = 0;
    state = scratch;
}

static void cw_plugin_close(void)
{
    state = NULL;
}

static uint16_t end_time(void)
{
    uint8_t clock[7] = {[4] = 0xff, [6] = 0xff};
    STOCK(0x135d4, rtc_fn)(clock);
    const unsigned hour = clock[4], second = clock[6];
    if (hour > 0x23 || (hour & 15) > 9 || second > 0x59 || (second & 15) > 9)
        return CW_TIME_UNKNOWN;
    return hour << 8 | second;
}

static void cw_plugin_receive(const int16_t *pcm, unsigned count, uint32_t first)
{
    struct cw_state *s = state;
    if (!s || !count || count > MAX_PCM)
        return;
    const unsigned tuned = receiver();
    const unsigned revision = s->revision;
    STORE(&s->revision, revision + 1);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    ++s->rx_frames;
    s->frame_words = count;
    unsigned peak = 0;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned level = (unsigned)(pcm[i] < 0 ? -pcm[i] : pcm[i]);
        if (level > peak)
            peak = level;
    }
    s->rx_peak = peak;
    if (tuned != s->receiver) {
        if (s->receiver)
            cw_discontinuity(&s->decoder);
        s->receiver = tuned;
        s->have_expected = 0;
    }
    if (!tuned) {
        s->have_expected = 0;
    } else {
        if (s->have_expected && s->expected != first)
            cw_discontinuity(&s->decoder);
        s->expected = first + count;
        s->have_expected = 1;
        const unsigned done = s->decoder.text_done;
        cw_feed(&s->decoder, pcm, count);
        const unsigned finished = s->decoder.text_done & ~done;
        if (finished) {
            const uint16_t time = end_time();
            for (unsigned i = 0; i < CW_SEGMENTS; ++i)
                if (finished & (1u << i))
                    s->ended_at[i] = time;
        }
    }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    STORE(&s->revision, revision + 2);
}

static void put_text(void *frame, const char *label, unsigned x, unsigned y, unsigned size)
{
    uint16_t glyphs[CW_TEXT_CHARS + 1];
    unsigned n = 0;
    while (n < sizeof(glyphs) / sizeof(glyphs[0]) && label[n]) {
        glyphs[n] = (uint8_t)label[n];
        ++n;
    }
    STOCK(0x23d64, text_fn)(frame, glyphs, n, size, size, 0xffff, 0x1082, x, y, 1, 0, 1);
}

static char *put_str(char *dest, const char *text)
{
    while (*text)
        *dest++ = *text++;
    return dest;
}

static char *put_u32(char *dest, unsigned value)
{
    char reverse[10];
    unsigned n = 0;
    do {
        reverse[n++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    while (n)
        *dest++ = reverse[--n];
    return dest;
}

#ifdef CW_DEBUG
/* Status line for debug builds only: speed, tone and captured frames. */
static void draw_caption(void *frame, const struct cw_state *s)
{
    char caption[26];
    char *out = caption;
    if (cw_wpm(&s->decoder)) {
        out = put_u32(out, cw_wpm(&s->decoder));
        out = put_str(out, "WPM ");
    } else
        out = put_str(out, "WAIT ");
    out = put_u32(out, cw_tone_hz(&s->decoder));
    out = put_str(out, " R");
    out = put_u32(out, s->rx_frames);
    *out = 0;
    put_text(frame, caption, CW_TEXT_X, CW_PANEL_Y + 5, 12);
}
#endif

struct cw_segment {
    char text[CW_COLUMNS];
    unsigned length, live;
    uint16_t time;
    unsigned done;
};

static void draw_line(void *frame, const char *text, unsigned len, unsigned y, int live)
{
    char buf[CW_TEXT_CHARS + 1];
    unsigned n = 0;
    if (live)
        buf[n++] = '>';
    for (unsigned i = 0; i < len; ++i)
        buf[n++] = text[i];
    buf[n] = 0;
    put_text(frame, buf, CW_TEXT_X, y, CW_FONT);
}

static void draw_end_time(void *frame, uint16_t time, unsigned y)
{
    char label[] = "-----:-----";
    if (time != CW_TIME_UNKNOWN) {
        label[3] = '0' + (time >> 12);
        label[4] = '0' + ((time >> 8) & 15);
        label[6] = '0' + ((time >> 4) & 15);
        label[7] = '0' + (time & 15);
    }
    put_text(frame, label, CW_TEXT_X, y, CW_FONT);
}

static unsigned transcript_rows(const struct cw_segment *seg)
{
    return 1 + (seg->length > seg->live) + seg->done;
}

static void draw_transcript(void *frame, const struct cw_segment *segments,
                            unsigned count, unsigned scroll)
{
    unsigned y = CW_TEXT_Y;
    for (unsigned i = 0; i < count; ++i) {
        const struct cw_segment *seg = &segments[i];
        const unsigned history = seg->length - seg->live;
        if (history) {
            const unsigned width = history > CW_TEXT_CHARS ? CW_TEXT_CHARS : history;
            const unsigned start = scroll % (history - width + 1);
            draw_line(frame, seg->text + start, width, y, 0);
            y += CW_LINE_H;
        }
        draw_line(frame, seg->text + history, seg->live, y, 1);
        y += CW_LINE_H;
        if (seg->done) {
            draw_end_time(frame, seg->time, y);
            y += CW_LINE_H;
        }
    }
}

static void cw_plugin_draw(uint16_t *frame, unsigned stride)
{
    struct cw_state *s = state;
    if (!s)
        return;
    const unsigned now = STOCK(0x1669c, clock_fn)();
    /* The sentinel pixel sits inside the panel; zero means the host cleared
       this back buffer and the full panel must repaint. */
    const unsigned wiped = frame[(CW_PANEL_Y + CW_PANEL_H - 1) * stride + CW_PANEL_X] == 0;
    if (!wiped && now - s->last_us < 100000u)
        return;
    struct cw_segment segments[CW_SEGMENTS];
    unsigned rows = 0, needs_scroll = 0;
    const unsigned before = LOAD(&s->revision);
    if (before & 1)
        return;
    const struct cw_decoder *d = &s->decoder;
    const unsigned count = d->text_count > CW_SEGMENTS ? CW_SEGMENTS : d->text_count;
    const unsigned first = d->text_row + CW_SEGMENTS + 1 - count;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned source = (first + i) % CW_SEGMENTS;
        struct cw_segment *seg = &segments[i];
        const unsigned len = d->text_length[source];
        seg->length = len > CW_COLUMNS ? CW_COLUMNS : len;
        /* The absolute count preserves wrap positions after the decoder
           evicts the oldest characters from its bounded transcript. */
        seg->live = (d->text_written[source] - 1) % CW_LIVE_CHARS + 1;
        if (seg->live > seg->length)
            seg->live = seg->length;
        seg->done = !!(d->text_done & (1u << source));
        seg->time = s->ended_at[source];
        for (unsigned j = 0; j < seg->length; ++j)
            seg->text[j] = d->text[source][j];
        const unsigned history = seg->length - seg->live;
        rows += transcript_rows(seg);
        needs_scroll |= history > CW_TEXT_CHARS;
    }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (before != LOAD(&s->revision))
        return;

    if (!needs_scroll) {
        s->scroll = 0;
        s->last_scroll_us = now;
    } else if (now - s->last_scroll_us >= CW_SCROLL_US) {
        s->last_scroll_us = now;
        ++s->scroll;
    }
    s->last_us = now;
    STOCK(0x625a0, fill_fn)(frame, 0x1082, CW_PANEL_Y, CW_PANEL_X, CW_PANEL_W, CW_PANEL_H);
#ifdef CW_DEBUG
    draw_caption(frame, s);
#endif
    unsigned visible = 0;
    while (rows > CW_TEXT_ROWS)
        rows -= transcript_rows(&segments[visible++]);
    draw_transcript(frame, segments + visible, count - visible, s->scroll);
    if (!count) {
        char diag[34];
        char *out = put_str(diag, "F");
        out = put_u32(out, s->frame_words);
        out = put_str(out, " H");
        out = put_u32(out, cw_strongest_hz(&s->decoder));
        out = put_str(out, " P");
        out = put_u32(out, s->rx_peak);
        out = put_str(out, " L");
        out = put_u32(out, cw_level(&s->decoder));
        *out = 0;
        put_text(frame, diag, CW_TEXT_X, CW_DIAG_Y, 12);
    }
}
