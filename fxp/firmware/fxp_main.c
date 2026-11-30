/* RX651 MAIN V01-13 FXP V2.0 Platform Adapter (TX/CW-only PA safety fuse) */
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
};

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
    u8 cw_len;
    char cw_buf[51];
};
enum { FXP_PHASE_IDLE = 0, FXP_PHASE_ACTIVE = 1, FXP_PHASE_STOPPING = 2 };
_Static_assert(__builtin_offsetof(struct fxp_main_session, phase) == 12, "RX hook offset");
_Static_assert(__builtin_offsetof(struct fxp_main_session, ui_state) == 15, "UI state offset");
_Static_assert(sizeof(struct fxp_main_session) == 84, "MAIN startup zero range");
static struct fxp_main_session *const tx = (void *)0x3f870u;

typedef void (*cat_fn)(const char *cmd, u8 is_set);

extern void stock_timer_tick(void);
extern void stock_beep(u32);
extern void stock_playback_jobs(void);
extern void stock_playback_other_jobs(void);
extern void stock_e8(const u8 *);
extern void stock_swr_prepare(void);
extern u8 stock_tx_allowed(u32);
extern u8 stock_select_vfo(unsigned);
extern u8 stock_vfo_mode(unsigned);
extern void stock_cat_set_freq(const char *cmd, u8 is_set, u8 fa_or_fb);
extern void stock_cat_set_split(const char *cmd, u8 is_set);
extern void stock_cat_set_mode(const char *cmd, u8 is_set);
extern void stock_cat_set_power(const char *cmd, u8 is_set);
extern void stock_cat_set_width(const char *cmd, u8 is_set);
extern void stock_cat_set_ks(const char *cmd, u8 is_set);
extern void stock_cat_km(const char *cmd, u8 is_set, u16 len);
extern void stock_cat_ky(const char *cmd);
extern void stock_cat_tx(const char *cmd, u8 is_set);
extern u8 sq9pd_swr_can_open(void);
extern void sq9pd_swr_open_tail(void);
extern void sq9pd_swr_start(void);
extern void sq9pd_swr_stop(void);
extern void sq9pd_swr_exit(void);
extern unsigned fxp_main_rf_state(void);
static void set_ui_mode(u8 mode);
static void tx_hb_fuse(void);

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

void fxp_main_service(void)
{
    if (tx->hb_seen && (tx->ticks - tx->last_hb_ticks) >= FXP_HB_TIMEOUT_TICKS)
        tx_hb_fuse();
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

__attribute__((used))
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

#define C2FN __attribute__((section(".c2_text"), noinline))

__attribute__((section(".c2_rodata")))
static const cat_fn fxp_cat_tbl[6] = {
    stock_cat_set_mode,
    stock_cat_set_width,
    stock_cat_set_power,
    stock_cat_set_split,
    stock_cat_set_ks,
    stock_cat_tx,
};

C2FN static void cw_stop(void)
{
    stock_cat_ky("KY00;");
    stock_cat_tx("TX0;", 1u);
    tx->cw_active = 0u;
    tx->cw_len = 0u;
}

C2FN static void tx_hb_fuse(void)
{
    if (tx->phase == FXP_PHASE_ACTIVE)
        unkey();
    if (tx->cw_active)
        cw_stop();
}

C2FN static void apply_freq(u8 vfo, u32 freq_hz)
{
    char cmd[13];
    cmd[0] = 'F';
    cmd[1] = vfo ? 'B' : 'A';
    u32 val = freq_hz;
    for (int i = 10; i >= 2; --i) {
        cmd[i] = (char)('0' + (val % 10u));
        val /= 10u;
    }
    cmd[11] = ';';
    cmd[12] = '\0';
    stock_cat_set_freq(cmd, 1u, vfo ? 5u : 4u);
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
                stock_cat_set_split("FT0;", 1u);
                tx->split_dirty = 0u;
            }
            if (B8(SWR_SCAN_OPEN))
                sq9pd_swr_exit();
        }
        tx->cw_len = 0u;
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
    if (op == FXP_OP_CW_CTRL) {
        if (arg3 == FXP_CW_SUB_TEXT_CHUNK) {
            for (u8 i = 0u; i < 4u && packet[4u + i] && tx->cw_len < 46u; ++i)
                tx->cw_buf[3u + tx->cw_len++] = (char)packet[4u + i];
        } else if (arg3 == FXP_CW_SUB_TEXT_FLUSH && tx->cw_len > 0u) {
            tx->cw_buf[0] = 'K'; tx->cw_buf[1] = 'M'; tx->cw_buf[2] = '1';
            u16 tot = (u16)(3u + tx->cw_len);
            tx->cw_buf[tot++] = ';'; tx->cw_buf[tot] = '\0';
            stock_cat_km(tx->cw_buf, 1u, tot);
            stock_cat_ky("KY61;");
            tx->cw_active = 1u;
            tx->cw_len = 0u;
        } else if (arg3 == FXP_CW_SUB_ABORT) {
            cw_stop();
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
    if (swr_open)
        return;

    if (op == FXP_OP_SET_FREQ) {
        const u32 w4_7 = (u32)packet[4] | ((u32)packet[5] << 8) |
                         ((u32)packet[6] << 16) | ((u32)packet[7] << 24);
        apply_freq(arg3 & 1u, w4_7);
    } else if (op >= FXP_OP_SET_MODE && op <= FXP_OP_CW_KEY) {
        char b[8];
        for (int i = 0; i < 6; ++i)
            b[i] = (char)packet[3 + i];
        b[6] = ';';
        b[7] = '\0';
        fxp_cat_tbl[op - FXP_OP_SET_MODE](b, 1u);
        if (op == FXP_OP_SET_SPLIT)
            tx->split_dirty = (b[2] == '1') ? 1u : 0u;
        else if (op == FXP_OP_CW_KEY)
            tx->cw_active = (b[2] == '1') ? 1u : 0u;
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
