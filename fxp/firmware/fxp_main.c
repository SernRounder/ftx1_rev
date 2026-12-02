/* RX651 MAIN V01-13 FXP V2.1 Platform Adapter
 * - TX/CW-only PA safety fuse (lease, heartbeat, auto unkey)
 * - Unified ASCII CAT RPC gateway (DISPLAY -> stock CAT dispatcher -> DISPLAY),
 *   with zero leakage to the external USB / RS-232 CAT ports. */
#include "fxp_link.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

#define B8(address)  (*(volatile u8 *)(address))
#define B16(address) (*(volatile u16 *)(address))
#define B32(address) (*(volatile u32 *)(address))

enum {
    FXP_TICKS_PER_MS      = 10u,
    FXP_MAX_TICKS         = 13500u * FXP_TICKS_PER_MS,
    FXP_KEY_WAIT_TICKS    = 280u * FXP_TICKS_PER_MS,
    FXP_HB_TIMEOUT_TICKS  = 1500u * FXP_TICKS_PER_MS,
    FXP_AUDIO_MODES_MASK  = 0x0FF3u,
    TX_CONTROL            = 0x801324u,
    TX_FREQUENCY          = 4u,
    VOICE_PTT             = 0x8013c5u - TX_CONTROL,
    VOICE_BASE            = 0x21b20u,
    PCM_SLOT              = 0u,
    VOICE_ACTIVE          = 0x21d3du - VOICE_BASE,
    PCM_PLAY              = 0x21d82u - VOICE_BASE,
    SWR_SCAN_OPEN         = 0x84c6u,

    /* Stock CAT engine (MAIN V01-13) */
    CAT_TOKEN_TBL         = 0xFFE80288u, /* 105 x 2-byte uppercase command tokens */
    CAT_TOKEN_COUNT       = 105u,
    CAT_RESP_BUF          = 0x00014730u, /* ASCII reply buffer (also used for "?;") */
    CAT_RESP_LEN          = 0x0003D268u, /* u16 reply length */
    CAT_ERR_FLAG          = 0x00014B44u, /* nonzero => command rejected */
    CAT_SRC_PORT          = 0x00800ED8u, /* reply port: 0 = internal (no CAT port) */
    DISP_TX_BUSY          = 0x0003C8EFu, /* stock DISPLAY-link transmitter busy */
};

/* Layout note: offsets 0..15 are consumed by fxp_main_hooks.S (RX hook, UI state).
 * Do not reorder the leading fields. */
struct fxp_main_session {
    volatile u32 ticks;
    u32 started, frequency;
    u8 phase, link, mode, ui_state;
    u32 max_ticks;
    u32 last_hb_ticks;
    u32 saved_freq_a;
    u8 saved_mode_a;
    u8 hb_seen;
    u8 split_dirty;
    u8 cw_active;
    u8 cat_req_len;
    u8 cat_req_seq;
    u8 cat_resp_pending;
    u8 cat_resp_err;
    u8 cat_resp_seq;
    u8 cat_resp_len;
    u8 cat_resp_off;
    u8 cat_pad;
    u8 cat_hdr[8];
    char cat_req[FXP_CAT_MAX_REQ + 1u]; /* +48 .. +103 */
    char cat_resp[FXP_CAT_MAX_RESP];    /* +104 .. +163 */
};
enum { FXP_PHASE_IDLE = 0, FXP_PHASE_ACTIVE = 1, FXP_PHASE_STOPPING = 2 };
_Static_assert(__builtin_offsetof(struct fxp_main_session, phase) == 12, "RX hook offset");
_Static_assert(__builtin_offsetof(struct fxp_main_session, ui_state) == 15, "UI state offset");
_Static_assert(sizeof(struct fxp_main_session) == 164, "MAIN startup zero range");
_Static_assert(__builtin_offsetof(struct fxp_main_session, cat_req) == __builtin_offsetof(struct fxp_main_session, cat_hdr) + 8u, "CAT frame layout");
static struct fxp_main_session *const tx = (void *)0x3f870u;

extern void stock_timer_tick(void);
extern void stock_beep(u32);
extern void stock_playback_jobs(void);
extern void stock_playback_other_jobs(void);
extern void stock_e8(const u8 *);
extern void stock_swr_prepare(void);
extern u8 stock_tx_allowed(u32);
extern u8 stock_select_vfo(unsigned);
extern u8 stock_vfo_mode(unsigned);
extern u8 sq9pd_swr_can_open(void);
extern void sq9pd_swr_open_tail(void);
extern void sq9pd_swr_start(void);
extern void sq9pd_swr_stop(void);
extern void sq9pd_swr_exit(void);
extern unsigned fxp_main_rf_state(void);
/* Stock CAT core: frame[0..1] = length, frame[8..] = ASCII command.
 * Replies land in CAT_RESP_BUF / CAT_RESP_LEN; rejections raise CAT_ERR_FLAG. */
extern void stock_cat_dispatch(const u8 *frame, u8 token_idx, u16 cmd_len);
/* Stock MAIN->DISPLAY single-slot frame enqueue; returns 0 when busy (retry later). */
extern u8 stock_disp_enqueue(const u8 *buf, u16 len);
static void set_ui_mode(u8 mode);
static void tx_hb_fuse(void);
static void cat_pump_resp(void);

__attribute__((noinline)) unsigned fxp_main_tx_mode(void)
{
    const unsigned mode = stock_vfo_mode(stock_select_vfo(2u));
    if ((tx->ui_state & FXP_LINK_MODE_MASK) != FXP_LINK_MODE_FXP)
        return 0u;
    return (mode < 12u && ((FXP_AUDIO_MODES_MASK >> mode) & 1u)) ? mode + 1u : 0u;
}

static __attribute__((noinline)) volatile u8 *voice_state(void)
{
    return (volatile u8 *)(B32(0x83b2c8u) + VOICE_BASE);
}

static inline volatile u8 *tx_control(void)
{
    volatile u8 *base = (void *)TX_CONTROL;
    __asm__("" : "+r"(base));
    return base;
}

static __attribute__((noinline)) void set_voice(volatile u8 *voice, u8 value)
{
    voice[PCM_SLOT] = value;
    voice[PCM_PLAY] = value;
    voice[VOICE_ACTIVE] = value;
}

static __attribute__((noinline)) void unkey(void)
{
    tx->phase = FXP_PHASE_STOPPING;
    B8(TX_CONTROL + VOICE_PTT) = 0;
    set_voice(voice_state(), 0);
}

void fxp_main_timer(void)
{
    stock_timer_tick();
    ++tx->ticks;
}

/* Lives in .payload (574 B budget): keep it a thin dispatcher into .c2_text. */
void fxp_main_service(void)
{
    if (tx->hb_seen && (tx->ticks - tx->last_hb_ticks) >= FXP_HB_TIMEOUT_TICKS)
        tx_hb_fuse();
    if (tx->cat_resp_pending)
        cat_pump_resp();
    const unsigned phase = tx->phase;
    if (phase != FXP_PHASE_ACTIVE) {
        stock_playback_jobs();
        if (phase == FXP_PHASE_STOPPING && fxp_main_rf_state() == FXP_LINK_IDLE)
            tx->phase = FXP_PHASE_IDLE;
        return;
    }
    stock_playback_other_jobs();
    const u32 elapsed = tx->ticks - tx->started;
    const unsigned state = fxp_main_rf_state();
    volatile u8 *const control = tx_control();
    if (B8(SWR_SCAN_OPEN) || state == FXP_LINK_BUSY ||
        elapsed >= (state == FXP_LINK_KEYED ? tx->max_ticks : FXP_KEY_WAIT_TICKS) ||
        !control[VOICE_PTT] || !voice_state()[PCM_PLAY] ||
        B32(control + TX_FREQUENCY) != tx->frequency || fxp_main_tx_mode() != tx->mode)
        unkey();
}

#define C2FN __attribute__((section(".c2_text"), noinline))
#define C4FN __attribute__((section(".c4_text"), noinline))

C2FN __attribute__((used))
void fxp_custom_plugins_click(unsigned arg)
{
    if (arg != 0u)
        return;
    if (B8(SWR_SCAN_OPEN) != 0) {
        stock_beep(3u);
        return;
    }
    set_ui_mode((tx->ui_state & FXP_LINK_MODE_MASK) == FXP_LINK_MODE_FXP
                ? FXP_LINK_MODE_NONE : FXP_LINK_MODE_FXP);
    stock_beep(1u);
}

C4FN static u8 cat_find_token(u8 c0, u8 c1)
{
    const u8 *tbl = (const u8 *)CAT_TOKEN_TBL;
    for (u8 i = 0u; i < CAT_TOKEN_COUNT; ++i) {
        if (tbl[2u * i] == c0 && tbl[2u * i + 1u] == c1)
            return i;
    }
    return 0xFFu;
}

/* Execute one complete ASCII CAT command through the stock dispatcher.
 * Returns 0 on success, 1 when the radio rejected it. The command is
 * normalized in place (uppercase token + NUL terminator). */
C4FN static u8 cat_exec_frame(u8 *frame, u8 len)
{
    u8 *cmd = frame + 8u;
    if (len < 3u || len > FXP_CAT_MAX_REQ || cmd[len - 1u] != ';')
        return 1u;
    for (u8 i = 0u; i < (u8)(len - 1u); ++i) {
        if (cmd[i] < 0x20u || cmd[i] >= 0x7Fu || cmd[i] == ';')
            return 1u;
    }
    u8 c0 = (u8)cmd[0];
    u8 c1 = (u8)cmd[1];
    if (c0 >= 'a' && c0 <= 'z')
        c0 = (u8)(c0 - 0x20u);
    if (c1 >= 'a' && c1 <= 'z')
        c1 = (u8)(c1 - 0x20u);
    /* Voice-memory TX bypasses the FXP lease fuse: never allowed from a plugin. */
    if (c0 == 'P' && c1 == 'B')
        return 1u;
    const u8 idx = cat_find_token(c0, c1);
    if (idx == 0xFFu)
        return 1u;
    cmd[0] = (char)c0;
    cmd[1] = (char)c1;
    cmd[len] = '\0';

    /* Stock CAT frame layout: [0..1] = length, [2..7] = 0, [8..] = ASCII. */
    frame[0] = len;
    frame[1] = 0u;
    for (u8 i = 2u; i < 8u; ++i)
        frame[i] = 0u;

    B8(CAT_ERR_FLAG) = 0u;
    B16(CAT_RESP_LEN) = 0u;
    B32(CAT_SRC_PORT) = 0u; /* keep replies internal: no USB / RS-232 leakage */
    stock_cat_dispatch(frame, idx, (u16)len);
    const u8 err = B8(CAT_ERR_FLAG) ? 1u : 0u;
    if (!err) {
        if (c0 == 'F' && c1 == 'T' && len == 4u)
            tx->split_dirty = (cmd[2] == '1') ? 1u : 0u;
        else if ((c0 == 'K' && c1 == 'Y' && len >= 5u) ||
                 (c0 == 'T' && c1 == 'X' && len == 4u)) {
            tx->cw_active = (c0 == 'K') ? !(len == 5u && cmd[2] == '0' && cmd[3] == '0') : cmd[2] != '0';
            if (tx->cw_active) {
                tx->last_hb_ticks = tx->ticks;
                tx->hb_seen = 1u;
            }
        }
    }
    return err;
}

/* Cleanup must not mutate ROM or an unrelated partially assembled request. */
C4FN static u8 cat_exec_lit(const char *cmd, u8 len)
{
    u8 frame[16];
    if (len > 7u)
        return 1u;
    for (u8 i = 0; i < len; ++i)
        frame[8u + i] = (u8)cmd[i];
    return cat_exec_frame(frame, len);
}

/* Flush one 0x43 response chunk towards DISPLAY as soon as the link is idle. */
C4FN static void cat_pump_resp(void)
{
    if (!tx->cat_resp_pending || B8(DISP_TX_BUSY) != 0u)
        return;
    const u8 rem = (u8)(tx->cat_resp_len - tx->cat_resp_off);
    const u8 n = (rem > FXP_CAT_RESP_CHUNK_MAX) ? FXP_CAT_RESP_CHUNK_MAX : rem;
    const u8 more = (rem > FXP_CAT_RESP_CHUNK_MAX) ? 1u : 0u;
    u8 pkt[FXP_CAT_RESP_BYTES];
    pkt[0] = FXP_CAT_RESP_CMD;
    pkt[1] = FXP_CAT_RESP_MAGIC0;
    pkt[2] = FXP_CAT_RESP_MAGIC1;
    pkt[3] = tx->cat_resp_seq;
    pkt[4] = (u8)((tx->cat_resp_err ? FXP_CAT_RFLAG_ERR : 0u) |
                  (more ? FXP_CAT_RFLAG_MORE : 0u) | (n & FXP_CAT_RLEN_MASK));
    for (u8 i = 0u; i < FXP_CAT_RESP_CHUNK_MAX; ++i)
        pkt[5u + i] = (i < n) ? (u8)tx->cat_resp[tx->cat_resp_off + i] : 0u;
    u8 sum = 0u;
    for (u8 i = 0u; i < FXP_CAT_RESP_BYTES - 1u; ++i)
        sum = (u8)(sum + pkt[i]);
    pkt[FXP_CAT_RESP_BYTES - 1u] = sum;
    if (stock_disp_enqueue(pkt, FXP_CAT_RESP_BYTES)) {
        tx->cat_resp_off = (u8)(tx->cat_resp_off + n);
        if (!more)
            tx->cat_resp_pending = 0u;
    }
}

/* Accept a DISPLAY chunk (<= 5 ASCII bytes). flags = pkt[3]. */
C4FN static void cat_req(const u8 *packet, u8 flags)
{
    const u8 seq = (u8)(flags & FXP_CAT_SEQ_MASK);
    u8 err = 1u;
    const u8 is_abort_hdr = (u8)((flags & ~FXP_CAT_FLAG_WANT_RESP) ==
                                 (FXP_CAT_FLAG_FIRST | FXP_CAT_FLAG_EXEC | FXP_CAT_SEQ_ABORT));
    const u8 is_ky00 = (u8)(is_abort_hdr && packet[4] == 'K' && packet[5] == 'Y' &&
                            packet[6] == '0' && packet[7] == '0' && packet[8] == ';');
    const u8 is_tx0 = (u8)(is_abort_hdr && packet[4] == 'T' && packet[5] == 'X' &&
                           packet[6] == '0' && packet[7] == ';' && packet[8] == 0u);
    /* P0 CW abort bypasses SWR mutex and uses stack frame so in-progress queries stay intact. */
    if (is_ky00 || is_tx0) {
        err = cat_exec_lit(is_ky00 ? "KY00;" : "TX0;", is_ky00 ? 5u : 4u);
        goto respond;
    }
    if (B8(SWR_SCAN_OPEN) || seq == FXP_CAT_SEQ_ABORT) {
        if (B8(SWR_SCAN_OPEN)) {
            tx->cat_req_len = 0u;
            tx->cat_req_seq = 0xFFu;
        }
        if (!(flags & FXP_CAT_FLAG_EXEC))
            return;
        goto respond;
    }
    if (flags & FXP_CAT_FLAG_FIRST) {
        tx->cat_req_len = 0u;
        tx->cat_req_seq = seq;
    } else if (seq != tx->cat_req_seq) {
        return;
    }
    for (u8 i = 0u; i < FXP_CAT_CHUNK_BYTES && packet[4u + i] && tx->cat_req_len < FXP_CAT_MAX_REQ; ++i)
        tx->cat_req[tx->cat_req_len++] = (char)packet[4u + i];
    if (!(flags & FXP_CAT_FLAG_EXEC))
        return;

    err = cat_exec_frame((u8 *)tx + __builtin_offsetof(struct fxp_main_session, cat_hdr), tx->cat_req_len);
    tx->cat_req_len = 0u;
respond:
    if (!(flags & FXP_CAT_FLAG_WANT_RESP))
        return;

    u16 raw_len = err ? 0u : B16(CAT_RESP_LEN);
    if (raw_len > FXP_CAT_MAX_RESP)
        raw_len = FXP_CAT_MAX_RESP;
    const volatile u8 *src = (const volatile u8 *)CAT_RESP_BUF;
    for (u16 i = 0u; i < raw_len; ++i)
        tx->cat_resp[i] = (char)src[i];
    tx->cat_resp_seq = seq;
    tx->cat_resp_err = err;
    tx->cat_resp_len = (u8)raw_len;
    tx->cat_resp_off = 0u;
    tx->cat_resp_pending = 1u;
    cat_pump_resp();
}

C2FN static void cw_stop(void)
{
    cat_exec_lit("KY00;", 5u);
    cat_exec_lit("TX0;", 4u);
    tx->cw_active = 0u;
}

C2FN static void tx_hb_fuse(void)
{
    if (tx->phase == FXP_PHASE_ACTIVE)
        unkey();
    if (tx->cw_active)
        cw_stop();
}

C2FN static void key(u8 token, u8 lease_sec)
{
    tx->link = (u8)(token << 2);
    volatile u8 *const control = tx_control();
    const u32 frequency = B32(control + TX_FREQUENCY);
    volatile u8 *const voice = voice_state();
    if (fxp_main_rf_state() != FXP_LINK_IDLE)
        return;
    const unsigned mode = fxp_main_tx_mode();
    tx->mode = (u8)mode;
    if (!mode ||
        control[VOICE_PTT] || B16(voice + PCM_PLAY) || voice[VOICE_ACTIVE] || voice[PCM_SLOT] ||
        !stock_tx_allowed(frequency))
        return;
    tx->started = tx->ticks;
    tx->max_ticks = lease_sec ? (u32)lease_sec * (1000u * FXP_TICKS_PER_MS) : FXP_MAX_TICKS;
    tx->frequency = frequency;
    tx->phase = FXP_PHASE_ACTIVE;
    set_voice(voice, 1u);
    control[VOICE_PTT] = 1u;
}

C2FN static void set_ui_mode(u8 mode)
{
    const unsigned previous = tx->ui_state;
    if (mode != (previous & FXP_LINK_MODE_MASK)) {
        if (mode == FXP_LINK_MODE_FXP) {
            tx->saved_freq_a = B32(TX_CONTROL + TX_FREQUENCY);
            tx->saved_mode_a = stock_vfo_mode(0u);
            tx->last_hb_ticks = tx->ticks;
        } else {
            if (tx->phase == FXP_PHASE_ACTIVE)
                unkey();
            if (tx->cw_active)
                cw_stop();
            if (tx->split_dirty) {
                cat_exec_lit("FT0;", 4u);
                tx->split_dirty = 0u;
            }
            if (B8(SWR_SCAN_OPEN))
                sq9pd_swr_exit();
        }
        tx->cat_req_len = 0u;
        tx->cat_resp_pending = 0u;
        tx->hb_seen = 0u;
    }
    const u8 revision = (u8)((previous + FXP_LINK_MODE_STEP) & FXP_LINK_MODE_REVISION);
    tx->ui_state = (u8)(FXP_LINK_MODE_TAG | revision | mode);
}

__attribute__((section(".c2_text"))) void fxp_main_swr_open_hook(void)
{
    stock_swr_prepare();
    set_ui_mode(FXP_LINK_MODE_NONE);
}

__attribute__((section(".c2_text"))) void fxp_main_command(const u8 *packet)
{
    if (packet[0] != FXP_LINK_COMMAND || packet[2] != FXP_LINK_MAGIC_B2) {
        stock_e8(packet);
        return;
    }
    const u8 op = packet[1];
    const u8 arg3 = packet[3];
    const u8 token = packet[4] & FXP_LINK_TOKEN_MASK;
    const u8 lease_sec = packet[FXP_LINK_LEASE_OFFSET];
    const unsigned phase = tx->phase;

    if (op == FXP_OP_MODE_CTRL) {
        if (arg3 < 2u)
            set_ui_mode(arg3 ? FXP_LINK_MODE_FXP : FXP_LINK_MODE_NONE);
        else {
            tx->last_hb_ticks = tx->ticks;
            tx->hb_seen = 1u;
        }
        return;
    }
    if (op == FXP_OP_BEEP) {
        stock_beep((arg3 == 3u) ? 3u : 1u);
        return;
    }
    if (op == FXP_OP_TX_STOP) {
        if (phase == FXP_PHASE_ACTIVE && tx->link == (u8)(token << 2))
            unkey();
        return;
    }
    if ((tx->ui_state & FXP_LINK_MODE_MASK) != FXP_LINK_MODE_FXP)
        return;

    volatile u8 *const swr_flag = (volatile u8 *)SWR_SCAN_OPEN;
    const u8 swr_open = swr_flag[0];
    if (op == FXP_OP_CAT_REQ) {
        cat_req(packet, arg3);
        return;
    }
    if (op == FXP_OP_TX_RENEW || op == FXP_OP_TX_START) {
        if (swr_open || lease_sec > FXP_LINK_MAX_LEASE_S)
            return;
        if (lease_sec && phase == FXP_PHASE_ACTIVE && tx->link == (u8)(token << 2)) {
            tx->started = tx->ticks;
            tx->max_ticks = (u32)lease_sec * (1000u * FXP_TICKS_PER_MS);
        } else if (op == FXP_OP_TX_START && phase == FXP_PHASE_IDLE &&
                   (arg3 & ~FXP_LINK_SPA) == tx->ui_state) {
            key(token, lease_sec);
        }
        return;
    }
    if (op == FXP_OP_SWR_CTRL) {
        if (phase != FXP_PHASE_IDLE)
            return;
        if (swr_open && arg3 == 3u) {
            sq9pd_swr_stop();
        } else if (swr_open && arg3 == 0u) {
            sq9pd_swr_exit();
        } else if (arg3 == 1u || arg3 == 2u) {
            if (!swr_open) {
                if (sq9pd_swr_can_open() != 1u) { stock_beep(3u); return; }
                stock_swr_prepare();
                swr_flag[0] = 1u;
                swr_flag[1] = packet[4] & 3u;
                sq9pd_swr_open_tail();
            }
            if (arg3 == 2u && B8(0x84dcu) == 0u) {
                swr_flag[1] = packet[4] & 3u;
                sq9pd_swr_start();
            }
        }
        return;
    }
}

__attribute__((section(".c2_rodata"), used))
const u8 fxp_custom_btn_table[] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x48, 0x42, 0x45, 0x36, 0x44, 0x08,
    0x09, 0x82, 0x2b, 0x49, 0x4a, 0x41, 0x2d, 0x0e, 0x07, 0x0a, 0x47, 0x0b,
    0x0c, 0x0f, 0x10, 0x11, 0x12, 0x13, 0x14, 0x4b, 0x4c, 0x16, 0x18, 0x17,
    0x7f, 0x6c, 0x62, 0x63, 0x6d, 0x6e, 0x5e, 0x65, 0x66, 0x83, 0x84, 0x80,
    0x68, 0x67, 0x69, 0x6a, 0x88, 0x81, 0x55, 0x5d, 0x59, 0x5a, 0x53, 0xe0,
    0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0x64, 0xe9, 0xee,
};

struct custom_key_entry {
    unsigned short code;
    u8 flag;
    u8 page;
    u32 id;
    void (*fn)(unsigned);
};
_Static_assert(sizeof(struct custom_key_entry) == 12, "MAIN key_table_entry size");

__attribute__((section(".c2_rodata"), aligned(4), used))
const struct custom_key_entry fxp_custom_key_plugins = {
    0x0596, 0, 0, FXP_CUSTOM_KEY_ID, fxp_custom_plugins_click,
};
