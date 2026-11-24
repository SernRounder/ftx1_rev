/* SSTV Robot 36 / Martin M2 SD plugin (SSTV.BIN). Loaded by the resident mode-plugin
   shell into the 32 KiB slot. PCM arrives through the host ring; decoded
   lines land in an RGB565 canvas inside the scratch arena and are
   blitted to Layer 5 next to a status column. Every completed frame is
   auto-saved as I:\FTX-1\SSTV\RX_%04d.BMP (atomic temp+rename). TX needs
   ABI v2 (touch routing and DMA ownership) and is intentionally absent. */

#include <stdint.h>
#include <stddef.h>
#include "mode_plugin.h"
#include "ft8_arm_api.h"
#include "sstv_robot36.h"

#define STOCK(offset, type) ((type)(0x60400000u + (offset)))
#define LOAD(p) __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define STORE(p, v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)

typedef unsigned (*clock_fn)(void);
typedef int (*sd_absent_fn)(void);
typedef void *(*dir_fn)(const char *);
typedef int (*dir_close_fn)(void *);
typedef int (*mkdir_fn)(const char *);
typedef int (*remove_fn)(const char *);
typedef int (*rename_fn)(const char *, const char *);
typedef void *(*open_fn)(const char *, const char *);
typedef size_t (*read_fn)(void *, size_t, size_t, void *);
typedef size_t (*write_fn)(const void *, size_t, size_t, void *);
typedef int (*close_fn)(void *);
typedef int (*errno_fn)(void);
typedef void (*fill_fn)(void *, unsigned, unsigned, unsigned, unsigned, unsigned);
typedef void (*text_fn)(void *, const uint16_t *, unsigned, unsigned, unsigned,
                        unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned);

enum {
    SCREEN_W = 800,
    SSTV_PANEL_Y = 120,
    SSTV_PANEL_H = 300,            /* paints 120..419; softkeys stay stock */
    SSTV_IMG_X = 16,
    SSTV_IMG_Y = 148,
    SSTV_STAT_X = 352,
    SSTV_STAT_Y = 150,
    SSTV_STAT_H = 26,
    BMP_HEADER_BYTES = 54,
    BMP_ROW_BYTES = SSTV_R36_WIDTH * 3,
    SSTV_CANVAS_HEIGHT = SSTV_M2_HEIGHT,
    SAVE_PROBES = 16,
};

_Static_assert(SSTV_IMG_Y + SSTV_CANVAS_HEIGHT <= SSTV_PANEL_Y + SSTV_PANEL_H,
               "SSTV image must fit above the softkeys");

struct sstv_state {
    sstv_r36_rx_t rx;                       /* codec context (worker side) */
    uint16_t canvas[SSTV_CANVAS_HEIGHT][SSTV_R36_WIDTH];
    uint64_t sample_seq;
    uint32_t expected;
    /* Display side (root task) */
    volatile uint32_t revision;
    uint32_t pcm_info;                     /* Frame length and peak in PCM counts. */
    uint32_t pcm_gaps, rx_status;
    uint16_t lines_decoded;
    uint8_t rx_complete, partial, late, mode;
    uint8_t save_status;                    /* 0 none, 1 saved, 2 failed */
    uint16_t saved_index;
    uint32_t last_us;
    uint32_t drawn_rev;
};

static struct sstv_state *state;

static void sstv_plugin_open(void *scratch, unsigned bytes);
static void sstv_plugin_receive(const int16_t *pcm, unsigned count, uint32_t first);
static void sstv_plugin_draw(uint16_t *frame, unsigned stride);
static void sstv_plugin_close(void);
static int sstv_plugin_save_frame(struct sstv_state *s);

__attribute__((section(".mode_rx_api"), used))
const struct mode_rx_plugin sstv_plugin = {
    sstv_plugin_open, sstv_plugin_receive, sstv_plugin_draw, sstv_plugin_close,
};

static unsigned image_height(const struct sstv_state *s)
{
    return s->mode == SSTV_M2_VIS_CODE ? SSTV_M2_HEIGHT : SSTV_R36_HEIGHT;
}

static void on_rx_line(uint16_t line_idx, const uint8_t *rgb888, uint32_t flags, void *user)
{
    struct sstv_state *s = user;
    if (flags & SSTV_R36_FLAG_FRAME_START) {
        s->mode = s->rx.mode;
        for (unsigned y = 0; y < image_height(s); ++y)
            for (unsigned x = 0; x < SSTV_R36_WIDTH; ++x)
                s->canvas[y][x] = 0;
        s->lines_decoded = s->rx_complete = s->partial = s->save_status = 0;
        s->late = (flags & SSTV_R36_FLAG_LATE_LOCK) != 0;
    }
    if (rgb888 && line_idx < image_height(s)) {
        sstv_r36_rgb888_to_rgb565(rgb888, s->canvas[line_idx], SSTV_R36_WIDTH);
        for (unsigned x = 0; x < SSTV_R36_WIDTH; ++x)
            if (s->canvas[line_idx][x] == 0u)
                s->canvas[line_idx][x] = 1u; /* stay opaque over Layer 0 */
        s->lines_decoded = line_idx + 1u;
    }
    if (flags & SSTV_R36_FLAG_FRAME_PARTIAL)
        s->partial = 1;
    if (flags & SSTV_R36_FLAG_FRAME_DONE)
        s->rx_complete = 1;
    STORE(&s->revision, s->revision + 1u);
}

static void sstv_plugin_open(void *scratch, unsigned bytes)
{
    if (bytes < sizeof(struct sstv_state))
        return;
    unsigned char *p = scratch;
    for (unsigned i = 0; i < sizeof(struct sstv_state); ++i)
        p[i] = 0;
    state = scratch;
    sstv_r36_rx_init(&state->rx, on_rx_line, scratch);
    STORE(&state->rx_status, (unsigned)SSTV_VIS_NONE << 8);
}

static void sstv_plugin_close(void)
{
    state = NULL;
}

static void sstv_plugin_receive(const int16_t *pcm, unsigned count, uint32_t first)
{
    struct sstv_state *s = state;
    if (!s || !count || count > FT8_FRAME_MAX_SAMPLES)
        return;
    /* The host copies the stock 16 kHz left plane. Preserve losses in its
       absolute sequence, including across the 32-bit counter wrap. */
    if (s->rx.seq_valid && first != s->expected) {
        s->sample_seq += (uint32_t)(first - s->expected);
        STORE(&s->pcm_gaps, s->pcm_gaps + 1u);
    }
    unsigned peak = 0;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned level = pcm[i] < 0 ? (unsigned)-(int)pcm[i] : (unsigned)pcm[i];
        if (level > peak)
            peak = level;
    }
    STORE(&s->pcm_info, (count << 16) | peak);
    sstv_r36_rx_feed(&s->rx, pcm, count, s->sample_seq);
    s->sample_seq += count;
    s->expected = first + count;
    STORE(&s->rx_status, ((unsigned)s->rx.vis_code << 8) | s->rx.state);
    if (s->rx_complete && !s->save_status) {
        s->save_status = sstv_plugin_save_frame(s) ? 1u : 2u;
        STORE(&s->revision, s->revision + 1u);
    }
}

/* --- status text helpers -------------------------------------------------- */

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

static char *put_pad4(char *dest, unsigned value)
{
    for (int shift = 12; shift >= 0; shift -= 4) {
        const unsigned digit = (value >> shift) & 15u;
        if (digit > 9u)
            return NULL;
        *dest++ = (char)('0' + digit);
    }
    return dest;
}

static void draw_text(void *frame, const char *text, unsigned x, unsigned y,
                      unsigned bg, unsigned size)
{
    uint16_t glyphs[40];
    unsigned n = 0;
    while (n < 40 && text[n]) {
        glyphs[n] = (uint8_t)text[n];
        ++n;
    }
    STOCK(0x23d64, text_fn)(frame, glyphs, n, size, size, 0xffffu, bg, x, y, 1, 0, 1);
}

/* --- auto-save (task context, stock FatFs) -------------------------------- */

static int close_retry(void *fp)
{
    for (int tries = 0; tries < 4; ++tries) {
        if (STOCK(0x69e90, close_fn)(fp) == 0)
            return 1;
        if (STOCK(0x76694, errno_fn)() != -31)
            return 0;
    }
    return 0;
}

static int ensure_sstv_dir(void)
{
    if (STOCK(0x3cc0, sd_absent_fn)())
        return 0;
    void *d = STOCK(0x75148, dir_fn)("I:\\FTX-1\\SSTV");
    if (d) {
        STOCK(0x751f0, dir_close_fn)(d);
        return 1;
    }
    STOCK(0x74c24, mkdir_fn)("I:\\FTX-1");
    STOCK(0x74c24, mkdir_fn)("I:\\FTX-1\\SSTV");
    d = STOCK(0x75148, dir_fn)("I:\\FTX-1\\SSTV");
    if (!d)
        return 0;
    STOCK(0x751f0, dir_close_fn)(d);
    return 1;
}

static int build_rx_path(char *path, unsigned index)
{
    char *out = put_str(path, "I:\\FTX-1\\SSTV\\RX_");
    out = put_pad4(out, index);
    if (!out)
        return 0;
    put_str(out, ".BMP");
    return 1;
}

static void put_le32(uint8_t *dst, uint32_t n)
{
    for (unsigned i = 0; i < 4u; ++i)
        dst[i] = (uint8_t)(n >> (i * 8u));
}

/* Writes a 24-bpp BMP. The stage2 VM proofs (V3) verified this
   byte layout against the stock FatFs, including the -31 busy close. */
static int sstv_plugin_save_frame(struct sstv_state *s)
{
    if (!ensure_sstv_dir())
        return 0;
    unsigned index = 1;
    char final_path[32];
    for (unsigned probe = 0; probe < SAVE_PROBES; ++probe) {
        if (!build_rx_path(final_path, probe + 1u))
            return 0;
        void *fp = STOCK(0x6995c, open_fn)(final_path, "rb");
        if (!fp)
            break;
        const int closed = close_retry(fp);
        (void)closed;
        index = probe + 2u;
    }
    if (index > 999u)
        index = 999u; /* probe budget exhausted: overwrite the last slot */
    if (!build_rx_path(final_path, index))
        return 0;
    const char *tmp = "I:\\FTX-1\\SSTV\\RX_TMP.BMP";
    void *fp = STOCK(0x6995c, open_fn)(tmp, "wb");
    if (!fp)
        return 0;
    const unsigned height = image_height(s);
    uint8_t hdr[BMP_HEADER_BYTES] = {
        [0] = 'B', [1] = 'M', [10] = BMP_HEADER_BYTES, [14] = 40u,
        [26] = 1u, [28] = 24u,
    };
    put_le32(hdr + 2, BMP_HEADER_BYTES + height * BMP_ROW_BYTES);
    put_le32(hdr + 18, SSTV_R36_WIDTH);
    put_le32(hdr + 22, height);
    put_le32(hdr + 34, height * BMP_ROW_BYTES);
    uint8_t row[BMP_ROW_BYTES];
    int ok = STOCK(0x6b51c, write_fn)(hdr, 1, sizeof(hdr), fp) == sizeof(hdr);
    for (int y = (int)height - 1; ok && y >= 0; --y) {
        sstv_r36_rgb565_to_rgb888(s->canvas[y], row, SSTV_R36_WIDTH);
        for (unsigned x = 0; x < SSTV_R36_WIDTH; ++x) {
            const uint8_t r = row[x * 3u + 0u];
            row[x * 3u + 0u] = row[x * 3u + 2u];
            row[x * 3u + 2u] = r;
        }
        ok = STOCK(0x6b51c, write_fn)(row, 1, sizeof(row), fp) == sizeof(row);
    }
    if (!close_retry(fp) || !ok) {
        STOCK(0x6c080, remove_fn)(tmp);
        return 0;
    }
    STOCK(0x6c080, remove_fn)(final_path);
    if (STOCK(0x6bcb8, rename_fn)(tmp, final_path) != 0)
        return 0;
    s->saved_index = (uint16_t)index;
    return 1;
}

/* --- Layer 5 drawing ------------------------------------------------------ */

static void sstv_plugin_draw(uint16_t *frame, unsigned stride)
{
    struct sstv_state *s = state;
    if (!s)
        return;
    const unsigned revision = LOAD(&s->revision);
    const unsigned now = STOCK(0x1669c, clock_fn)();
    const unsigned height = image_height(s);
    const unsigned wiped = frame[SSTV_PANEL_Y * stride] == 0u ||
                           frame[(SSTV_IMG_Y + height - 1u) * stride +
                                 SSTV_IMG_X + SSTV_R36_WIDTH - 1u] == 0u;
    if (!wiped && revision == s->drawn_rev && now - s->last_us < 250000u)
        return;
    s->last_us = now;
    s->drawn_rev = revision;
    STOCK(0x625a0, fill_fn)(frame, 0x18e3u, SSTV_PANEL_Y, 0, SCREEN_W, SSTV_PANEL_H);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    const unsigned lines = s->lines_decoded;
    for (unsigned y = 0; y < lines && y < height; ++y) {
        uint16_t *dst = frame + (SSTV_IMG_Y + y) * stride + SSTV_IMG_X;
        const uint16_t *src = s->canvas[y];
        for (unsigned x = 0; x < SSTV_R36_WIDTH; ++x)
            dst[x] = src[x];
    }
    const char *title = s->mode == SSTV_M2_VIS_CODE ? "SSTV M2" : s->mode ? "SSTV R36" : "SSTV RX";
    draw_text(frame, title, 16, 124, 0x18e3u, 18);
    char line[28];
    char *out = put_str(line, "LINES ");
    out = put_u32(out, lines);
    out = put_str(out, "/");
    out = put_u32(out, height);
    *out = 0;
    draw_text(frame, line, SSTV_STAT_X, SSTV_STAT_Y, 0x18e3u, 16);
    const unsigned pcm = LOAD(&s->pcm_info);
    const unsigned status = LOAD(&s->rx_status);
    const unsigned phase = status & 255u;
    const unsigned vis = status >> 8;
    const char *progress = "WAIT SSTV SYNC";
    if (s->partial)
        progress = "PARTIAL IMAGE";
    else if (phase == RX_STATE_DECODE)
        progress = s->late ? "RX WITHOUT VIS" : "RX LINE LOCK";
    else if (phase == RX_STATE_RESYNC_LINE)
        progress = "REACQUIRING LINE";
    else if (phase == RX_STATE_SYNC0)
        progress = "WAIT LINE SYNC";
    else if (phase != RX_STATE_HUNT_LEADER)
        progress = "READING VIS";
    else if (!pcm)
        progress = "NO PCM";
    else if (!(pcm & 0xffffu))
        progress = "PCM SILENT";

    const unsigned save_status = s->save_status;
    if (save_status == 1u) {
        out = put_pad4(put_str(line, "SAVED RX_"), s->saved_index);
        if (out) {
            *out = 0;
            progress = line;
        } else
            progress = "SAVED";
    } else if (save_status == 2u)
        progress = "SAVE FAIL";
    draw_text(frame, progress, SSTV_STAT_X, SSTV_STAT_Y + SSTV_STAT_H, 0x18e3u, 16);

    out = put_str(line, "PCM ");
    out = put_u32(out, pcm >> 16);
    out = put_str(out, " P");
    out = put_u32(out, pcm & 0xffffu);
    out = put_str(out, " G");
    out = put_u32(out, LOAD(&s->pcm_gaps));
    *out = 0;
    draw_text(frame, line, SSTV_STAT_X, SSTV_STAT_Y + 2u * SSTV_STAT_H, 0x18e3u, 16);

    if (vis != SSTV_VIS_NONE) {
        if (vis == SSTV_VIS_INVALID)
            out = put_str(line, "VIS INVALID");
        else {
            out = put_u32(put_str(line, "VIS "), vis);
            const char *name = vis == SSTV_R36_VIS_CODE ? " ROBOT 36" :
                               vis == SSTV_M2_VIS_CODE ? " MARTIN M2" : " UNSUPPORTED";
            out = put_str(out, name);
        }
        *out = 0;
        draw_text(frame, line, SSTV_STAT_X, SSTV_STAT_Y + 3u * SSTV_STAT_H, 0x18e3u, 16);
    }
}
