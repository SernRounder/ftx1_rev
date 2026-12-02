/* DISPLAY V01-10 (RZ/A1H) FXP V2.1-dev Trusted Single-Plugin Exokernel
 * Compiled STRICTLY with -mthumb -mfloat-abi=soft (ZERO VFP/NEON insns in ISR/Plane 0). */

#include <stddef.h>
#include <stdint.h>
#include "../include/fxp_types.h"
#include "../include/fxp_input.h"
#include "../include/fxp_manifest.h"
#include "../include/fxp_sdk.h"
#include "../host/fxp_gfx.h"
#include "../dsp/fxp_dsp.h"
#include "fxp_link.h"

#define REG8(addr)  (*(volatile uint8_t *)(addr))
#define REG16(addr) (*(volatile uint16_t *)(addr))
#define REG32(addr) (*(volatile uint32_t *)(addr))
#define STOCK_PTR(off, type) ((type)(0x60400000u + (off)))

#define LOAD(p)     __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define STORE(p, v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)

enum {
    FXP_STATE_MAGIC        = 0x46585032u, /* "FXP2" (checked by fxp_fb_get) */

    FXP_L2_PT_BASE         = 0x607B8000u, /* 3 * 1 KiB = 3072 B, 1 KiB aligned */
    FXP_SRAM_EXT_BASE      = 0x607B8C00u,
    FXP_SRAM_EXT_SIZE      = 0x00005C00u, /* 23 KiB */
    FXP_VFP_STATE_BASE     = 0x607BE800u, /* 2 KiB per-task VFP/NEON context table */
    FXP_VFP_STATE_SIZE     = 0x00000800u,
    FXP_VFP_MAGIC          = 0x56465032u, /* "VFP2" */
    FXP_VFP_MAX_SLOTS      = 6u,
    FXP_SRAM_STATE_BASE    = 0x607BF000u,
    FXP_SRAM_STATE_SIZE    = 0x00000FF0u, /* 0x607BFFF0..0x607BFFFC left for VM guards */

    FXP_FAST_SRAM_BYTES    = 208u * 1024u, /* Single clean block carved from app_pool */
    FXP_TASK_BOOT_STACK    = 512u,
    FXP_MAX_TASKS          = 4u,
    FXP_MAX_FLGS           = 8u,
    FXP_MAX_APPS           = 16u,

    FXP_RX_SLOTS           = 8u,
    FXP_RX_MAX_SAMPLES     = 2000u,
    FXP_TX_SLOTS           = 8u,
    FXP_TX_FRAME_BYTES     = 0x2260u,
    FXP_TX_SAMPLES         = 800u,
    FXP_SCOPE_SLOTS        = 4u,
    FXP_IN_QUEUE_CAP       = 32u,

    FXP_LINK_P0_CAP        = 8u,
    FXP_LINK_P1_CAP        = 16u,
    FXP_LINK_P2_CAP        = 8u,

    L5_FB_A_ADDR           = 0x60000000u,
    L4_FB_A_ADDR           = 0x600BB800u,
    L3_FB_ADDR             = 0x60177000u,
    L5_FB_B_ADDR           = 0x60232800u,
    L4_FB_B_ADDR           = 0x602EE000u,
    FB_BYTES               = 800u * 480u * 2u,

    FXP_EXTRA_VRAM_BASE    = 0x600BC000u, /* 272 KiB WB-Cached reclaimed L4-A tail */
    FXP_EXTRA_VRAM_END     = 0x60100000u,
    FXP_INPLACE_AD_BASE    = 0x60217000u,
    FXP_INPLACE_AD_BYTES   = 0x60232700u - FXP_INPLACE_AD_BASE,

    FXP_MMU_L1_600_ADDR    = 0x606DD800u,
    FXP_MMU_L1_600_STOCK   = 0x60010C02u,
    FXP_MMU_L1_601_STOCK   = 0x60110C02u,
    FXP_MMU_L1_602_STOCK   = 0x60210C02u,
    FXP_L2_WB_EXEC         = 0x0000003Eu,
    FXP_L2_WB_DATA         = 0x0000003Fu,
    FXP_L2_WC_DATA         = 0x00000073u,
    FXP_L2_SO_DATA         = 0x00000433u,

    STOCK_UI_ADDR          = 0x60935BB4u,
    STOCK_UI_LOOP_STATE    = 0x607C07B4u,
    STOCK_UI_LAYOUT        = 0x60939947u,
    STOCK_SHUTDOWN_COMMAND = 0x13u,
    STOCK_SHUTDOWN_PENDING = 0x14u,
    STOCK_STATUS_METER_PAGE = 3u,
    STOCK_STATUS_LEDS       = 0x1Fu,
    STOCK_TX_LED_A          = 0x02u,
    STOCK_TX_LED_B          = 0x20u,
    STOCK_STATUS_PO        = 0x9Cu,
    STOCK_STATUS_SWR       = 0xA1u,
    STOCK_VFO_MODE         = 0xA3u,
    STOCK_VFO_FOCUS        = 0xA4u,
    STOCK_VFO_METER        = 0xCEu,
    STOCK_VFO_METER_LEVEL  = 0xCFu,
    STOCK_METER_PO         = 0u,
    STOCK_METER_SWR        = 5u,
    STOCK_VFO_CW_PITCH     = 0xDDu,
    STOCK_VFO_STRIDE       = 0x4Cu,
    STOCK_TX_SEEN          = 1u,
    STOCK_TX_ACTIVE        = 2u,
    TX_METER_VALID         = 1u << 8,
    TX_METER_NATIVE        = 1u << 9,
    TX_METER_HOLD_MS       = 1100u,
    STOCK_SILENCE_ADDR     = 0x6095C500u,
    STOCK_DMA3_STATUS      = 0xE82000E4u,
    STOCK_DMA3_BUSY        = 1u << 2,
    STOCK_DMA3_ERROR       = 1u << 4,

    STOCK_CALL_OFFSET      = 0x13Eu,
    STOCK_CALL_LEN         = 10u,
    FXP_TX_COOLDOWN_MS     = 160u,
};

struct fxp_rx_slot {
    uint32_t count;
    uint32_t first_sample;
    uint32_t capture_us;
    int16_t  pcm[FXP_RX_MAX_SAMPLES];
};

struct fxp_tx_frame {
    _Alignas(32) uint16_t words[FXP_TX_FRAME_BYTES / sizeof(uint16_t)];
};

struct fxp_app_entry {
    struct fxp_manifest manifest;
    char     path[80];
    uint32_t file_bytes;
    uint8_t  valid;
    uint8_t  pad[3];
};

struct fxp_v2_task_slot {
    int      tid;
    volatile uint8_t active;
    volatile uint8_t running;
    uint8_t  prio;
    uint8_t  pad;
    void   (*fn)(void *);
    void    *arg;
    uintptr_t stack_top;
};

struct fxp_v2_flg_slot {
    int     flgid;
    uint8_t in_use;
    uint8_t pad[3];
};

struct fxp_sram_ext {
    uint8_t  link_p0[FXP_LINK_P0_CAP][FXP_LINK_BYTES];
    uint8_t  link_p1[FXP_LINK_P1_CAP][FXP_LINK_BYTES];
    uint8_t  link_p2[FXP_LINK_P2_CAP][FXP_LINK_BYTES];
    uint32_t link_p0_wr, link_p0_rd;
    uint32_t link_p1_wr, link_p1_rd;
    uint32_t link_p2_wr, link_p2_rd;

    _Alignas(8) uint8_t task_boot_stacks[FXP_MAX_TASKS][FXP_TASK_BOOT_STACK];
    struct fxp_app_entry apps[FXP_MAX_APPS];
    uint16_t swr_latched[101];
    struct fxp_v2_ctx ctx;
    struct fxp_mem_span spans[3];
    size_t span_count;
    int16_t tmp_pcm[1024];
    int16_t rx_hb_hist[22];
    int16_t tx_hb_hist[12];
    uint8_t rx_hb_phase;
    uint8_t hb_pad[3];
    int16_t rx_hb_work[22 + FXP_RX_MAX_SAMPLES];
};

struct fxp_display_state {
    uint32_t magic;
    uint8_t  vram_owned; /* offset 4: checked by fxp_fb_get */
    uint8_t  active_requested;
    uint8_t  rx_enabled;
    uint8_t  link_token;
    uint8_t  mode_report;
    uint8_t  tx_phase;
    uint8_t  tx_started_by_us;
    uint8_t  tx_closing;
    uint8_t  tx_lease_state; /* enum fxp_tx_state */
    uint8_t  tx_status_token;
    uint8_t  swr_owned;
    uint8_t  swr_span;
    uint8_t  touch_down;
    uint8_t  touch_suppress_until_up;
    uint8_t  swr_closing;
    uint8_t  exit_retries;
    uint8_t  tx_fault;

    uint16_t last_touch_x;
    uint16_t last_touch_y;
    uint16_t tx_power_tenths;
    uint16_t tx_hang_ms;
    uint16_t tx_swr_limit;
    uint16_t tx_ptt_lead_ms;

    uint32_t code_slot_bytes;
    uint32_t prev_pmccntr;
    uint32_t pmccntr_rem;
    uint32_t ms_now;

    uint32_t tx_lease_ms;
    uint32_t tx_lease_until_ms;
    uint32_t tx_key_req_ms;
    uint32_t tx_stop_start_ms;
    uint32_t tx_stop_retry_ms;
    uint32_t tx_hang_until_ms;
    uint32_t tx_cooldown_until_ms;
    uint32_t tx_high_swr_ms;
    uint32_t tx_status_ms;
    uint32_t last_hb_ms;
    uint32_t last_rtc_ms;
    uint32_t swr_closing_until_ms;
    uint32_t exit_retry_ms;
    uint64_t tx_target_utc_us;

    uint32_t sample_rate_hz;
    uint32_t rx_total_samples;
    uint32_t rx_dropped_samples;
    uint32_t tx_underruns;
    uint32_t resamp_phase_fp;
    int16_t  tx_prev_samp;
    uint8_t  rf_status;
    uint8_t  reserved0;

    volatile uint32_t utc_seq;
    int64_t  utc_base_us;
    uint32_t utc_anchor_mono_us;
    int64_t  utc_offset_us;
    uint8_t  utc_anchored;
    uint8_t  utc_last_bcd_sec;
    uint8_t  utc_source;
    uint8_t  utc_locked;

    uint32_t vfo_a_hz;
    uint32_t vfo_b_hz;
    uint32_t tx_freq_hz;
    uint16_t filter_hz;
    uint16_t swr_x100;
    uint8_t  mode_a_raw;
    uint8_t  mode_b_raw;
    uint8_t  vfo_focus;
    uint8_t  s_meter_raw;
    uint8_t  sql_level;
    uint8_t  af_vol;
    uint8_t  alc_percent;
    uint8_t  vdd_deci_volts;
    uint8_t  cw_wpm;
    uint8_t  cw_tx_queued;
    uint8_t  split_enabled;
    uint8_t  spa_present;
    uint8_t  swr_open;
    char     my_call[16];

    uint32_t in_wr, in_rd;
    struct fxp_input_event in_q[FXP_IN_QUEUE_CAP];
    uint32_t key_passthrough_mask;
    uint8_t  dial_passthrough_mask;
    uint8_t  plugin_running;
    uint8_t  launcher_dirty;
    uint8_t  launcher_sel;
    uint8_t  app_count;
    char     launcher_err[32];

    uint32_t rx_wr, rx_rd;
    uint32_t tx_wr, tx_rd, tx_dma_state;
    const struct fxp_tx_frame *tx_borrowed;
    uint16_t tx_accum_cnt;

    int      rx_notify_flgid;
    uint32_t rx_notify_bit;
    int      tx_notify_flgid;
    uint32_t tx_notify_bit;

    struct fxp_v2_task_slot tasks[FXP_MAX_TASKS];
    struct fxp_v2_flg_slot  flgs[FXP_MAX_FLGS];
    int      fs_semid;

    void    *fast_sram_raw;
    void    *fast_sram_base;
    uint32_t fast_sram_bytes;

    uint8_t *r6_ctx;
    uint32_t l5_latched_fb;
    uint32_t l5_last_flip_ms;
    uint8_t  l5_back_idx;
    uint8_t  link_pumping;
    uint8_t  ui_tid;
    uint8_t  pad_end;
    uint8_t  stock_tx;
    uint32_t tx_meter_sample_ms[2];
    uint16_t tx_meter_sample[2];

    /* Unified DISPLAY <-> MAIN ASCII CAT RPC state */
    int      cat_semid;
    int      cat_flgid;
    uint32_t cat_cw_seq_mask;
    uint8_t  cat_next_seq;
    volatile uint8_t cat_wait_active;
    uint8_t  cat_wait_seq;
    volatile uint8_t cat_resp_done;
    uint8_t  cat_resp_err;
    uint8_t  cat_resp_len;
    uint8_t  cat_pad[2];
    char     cat_resp_buf[FXP_CAT_MAX_RESP + 4u];

    /* RSPI2 SDR 800-bin RF spectrum capture ring state */
    uint8_t  scope_enabled;
    uint8_t  scope_pad[3];
    uint32_t scope_wr;
    uint32_t scope_rd;
    uint32_t scope_total_frames;
    uint32_t scope_dropped_frames;
    int      scope_notify_flgid;
    uint32_t scope_notify_bit;
};

struct fxp_vfp_slot {
    uint32_t fpscr;
    uint32_t pad;
    uint64_t d[32];
    uint64_t align_pad; /* 272 B = 0x110 */
};

struct fxp_vfp_state {
    uint32_t magic;                  /* +0x000: "VFP2" */
    uint32_t active_cnt;             /* +0x004 */
    uint32_t owner_tid;              /* +0x008 */
    uint32_t saved_cpacr;            /* +0x00C */
    uint32_t saved_fpexc;            /* +0x010 */
    uint8_t  slot_used[FXP_VFP_MAX_SLOTS]; /* +0x014 */
    uint8_t  pad[6];                 /* +0x01A */
    uint8_t  tid_to_slot[256];       /* +0x020: 0xFF = non-VFP */
    struct fxp_vfp_slot slots[FXP_VFP_MAX_SLOTS]; /* +0x120 */
};

struct fxp_audio_dma_arena {
    struct fxp_rx_slot rx_slots[FXP_RX_SLOTS];
    struct fxp_tx_frame tx_frames[FXP_TX_SLOTS];
    int16_t tx_accum[FXP_TX_SAMPLES * 2u];
    struct fxp_scope_frame scope_slots[FXP_SCOPE_SLOTS];
};

static uint32_t (*const L2_PT)[256] = (uint32_t (*)[256])FXP_L2_PT_BASE;
static struct fxp_sram_ext *const EXT = (struct fxp_sram_ext *)FXP_SRAM_EXT_BASE;
static struct fxp_vfp_state *const VFP = (struct fxp_vfp_state *)FXP_VFP_STATE_BASE;
static struct fxp_display_state *const DS = (struct fxp_display_state *)FXP_SRAM_STATE_BASE;
static struct fxp_audio_dma_arena *const AD = (struct fxp_audio_dma_arena *)FXP_INPLACE_AD_BASE;

_Static_assert(sizeof(struct fxp_sram_ext) <= FXP_SRAM_EXT_SIZE,
               "FXP SRAM EXT exceeds 23 KiB budget");
_Static_assert(sizeof(struct fxp_vfp_slot) == 0x110u,
               "fxp_vfp_slot stride must be 0x110 for asm shift-add");
_Static_assert(sizeof(struct fxp_vfp_state) <= FXP_VFP_STATE_SIZE,
               "FXP VFP state exceeds 2 KiB budget");
_Static_assert(__builtin_offsetof(struct fxp_vfp_state, active_cnt) == 0x004u, "vfp active_cnt");
_Static_assert(__builtin_offsetof(struct fxp_vfp_state, owner_tid) == 0x008u, "vfp owner_tid");
_Static_assert(__builtin_offsetof(struct fxp_vfp_state, saved_cpacr) == 0x00Cu, "vfp saved_cpacr");
_Static_assert(__builtin_offsetof(struct fxp_vfp_state, saved_fpexc) == 0x010u, "vfp saved_fpexc");
_Static_assert(__builtin_offsetof(struct fxp_vfp_state, slot_used) == 0x014u, "vfp slot_used");
_Static_assert(__builtin_offsetof(struct fxp_vfp_state, tid_to_slot) == 0x020u, "vfp tid_to_slot");
_Static_assert(__builtin_offsetof(struct fxp_vfp_state, slots) == 0x120u, "vfp slots");
_Static_assert(sizeof(struct fxp_display_state) <= FXP_SRAM_STATE_SIZE,
               "FXP SRAM state exceeds reserved 0x607BF000 region");
_Static_assert(sizeof(struct fxp_audio_dma_arena) <= FXP_INPLACE_AD_BYTES,
               "FXP audio DMA arena exceeds AD bounds");
_Static_assert(__builtin_offsetof(struct fxp_display_state, vram_owned) == 4,
               "fxp_fb_get expects vram_owned at DS offset 4");

extern int fxp_vfp_call(int (*fn)(void *), void *arg);
extern uint32_t fxp_radio_dma_source(uintptr_t stock);
extern void fxp_radio_dma_done(void);
extern void fxp_sq9pd_swr_service(void);
extern void fxp_v2_task_entry(uint32_t slot);

struct vdc5_read_chg {
    uint32_t    gr_base;
    const void *width_read_fb;
    const void *gr_grc;
    const void *gr_disp_sel;
};

struct fxp_task_params {
    uint32_t attr;
    uint32_t exinf;
    void   (*entry)(uint32_t);
    uint32_t priority;
    uint32_t stack_bytes;
    void    *stack;
    const char *name;
};

struct fxp_cflg_params {
    uint32_t atr;
    uint32_t iflgptn;
    const char *name;
};

struct fxp_csem_params {
    uint32_t atr;
    int32_t  isemcnt;
    int32_t  maxsem;
    const char *name;
};

typedef void (*void_fn)(void);
typedef void (*u32_fn)(uint32_t);
typedef void (*vdc_latch_fn)(uint32_t, uint32_t, const struct vdc5_read_chg *);
typedef int  (*vdc_ck_fn)(uint32_t, uint32_t, uint32_t, const void *);
typedef void (*zero_fn)(void *, uint32_t);
typedef void (*cache_op_fn)(const void *, size_t);
typedef void (*proto_send_fn)(const void *, uint32_t);
typedef void (*rtc_fn)(uint8_t *);
typedef uint32_t (*stock_audio_fn)(const volatile uint16_t *);
typedef void (*stock_scope_fn)(const volatile uint8_t *);
typedef int (*fat_close_fn)(void *);
typedef int (*fat_errno_fn)(void);
typedef void *(*fat_open_fn)(const char *, const char *);
typedef size_t (*fat_read_fn)(void *, size_t, size_t, void *);
typedef size_t (*fat_write_fn)(const void *, size_t, size_t, void *);
typedef int (*fat_mkdir_fn)(const char *);
typedef int (*fat_remove_fn)(const char *);
typedef int (*fat_rename_fn)(const char *, const char *);
typedef void *(*fat_opendir_fn)(const char *);
typedef const void *(*fat_readdir_fn)(void *);
typedef int (*fat_closedir_fn)(void *);
typedef int (*sd_absent_fn)(void);

typedef int (*cre_flg_fn)(uint32_t, const struct fxp_cflg_params *);
typedef int (*set_flg_fn)(uint32_t, uint32_t);
typedef int (*clr_flg_fn)(uint32_t, uint32_t);
typedef int (*twai_flg_fn)(uint32_t, uint32_t, uint32_t, uint32_t *, int32_t);
typedef int (*cre_sem_fn)(uint32_t, const struct fxp_csem_params *);
typedef int (*sig_sem_fn)(uint32_t);
typedef int (*twai_sem_fn)(uint32_t, int32_t);
typedef int (*chg_pri_fn)(uint32_t, int32_t);

/* ---- Utility Helpers (Zero VFP/libm) ----------------------------------- */

static void mem_zero_fast(void *dst, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    if ((((uintptr_t)d | n) & 3u) == 0u) {
        uint32_t *dw = (uint32_t *)dst;
        const size_t nw = n >> 2;
        for (size_t i = 0u; i < nw; ++i)
            dw[i] = 0u;
        return;
    }
    for (size_t i = 0u; i < n; ++i)
        d[i] = 0u;
}

static void mem_copy_fast(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if ((((uintptr_t)d | (uintptr_t)s | n) & 3u) == 0u) {
        uint32_t *dw = (uint32_t *)dst;
        const uint32_t *sw = (const uint32_t *)src;
        const size_t nw = n >> 2;
        for (size_t i = 0u; i < nw; ++i)
            dw[i] = sw[i];
        return;
    }
    for (size_t i = 0u; i < n; ++i)
        d[i] = s[i];
}

static size_t cstr_len(const char *s)
{
    size_t n = 0u;
    while (s && s[n])
        ++n;
    return n;
}

static void cstr_copy(char *dst, const char *src, size_t cap)
{
    if (!cap)
        return;
    size_t i = 0u;
    while (src && i + 1u < cap && src[i]) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

static int ends_with_fxp_ci(const char *name)
{
    size_t n = cstr_len(name);
    if (n < 4u)
        return 0;
    const char *e = name + n - 4u;
    return e[0] == '.' &&
           (e[1] == 'f' || e[1] == 'F') &&
           (e[2] == 'x' || e[2] == 'X') &&
           (e[3] == 'p' || e[3] == 'P');
}

static uint32_t bswap32(uint32_t x)
{
    return ((x & 0x000000FFu) << 24) |
           ((x & 0x0000FF00u) << 8)  |
           ((x & 0x00FF0000u) >> 8)  |
           ((x & 0xFF000000u) >> 24);
}

static uint32_t crc32_le(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    while (len--) {
        crc ^= *p++;
        for (unsigned b = 0u; b < 8u; ++b)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static int fmt_u32(char *dst, size_t cap, uint32_t v)
{
    char tmp[12];
    unsigned n = 0u;
    do {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v && n < sizeof(tmp));
    unsigned i = 0u;
    while (n && i + 1u < cap)
        dst[i++] = tmp[--n];
    dst[i] = '\0';
    return (int)i;
}

/* ---- Monotonic Time & Lock-Free Seqlock UTC Sync ----------------------- */

static uint32_t time_now_us(void)
{
    return STOCK_PTR(0x1669cu, uint32_t (*)(void))();
}

static uint32_t time_now_ms(void)
{
    uint32_t cpsr;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    const uint32_t cur = time_now_us();
    const uint32_t delta = cur - DS->prev_pmccntr;
    const uint32_t tot = DS->pmccntr_rem + delta;
    DS->prev_pmccntr = cur;
    DS->ms_now += tot / 1000u;
    DS->pmccntr_rem = tot % 1000u;
    const uint32_t now = DS->ms_now;
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
    return now;
}

static int bcd2bin(uint8_t v)
{
    return (int)(((v >> 4) & 0x0Fu) * 10u + (v & 0x0Fu));
}

static uint64_t ymd_hms_to_unix_s(int y, int m, int d, int hh, int mm, int ss)
{
    int64_t yr = y - (m <= 2);
    int64_t era = (yr >= 0 ? yr : yr - 399) / 400;
    uint32_t yoe = (uint32_t)(yr - era * 400);
    uint32_t doy = (153u * (uint32_t)(m + (m > 2 ? -3 : 9)) + 2u) / 5u + (uint32_t)d - 1u;
    uint32_t doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    int64_t days = era * 146097 + (int64_t)doe - 719468;
    if (days < 0) days = 0;
    return (uint64_t)days * 86400ull + (uint64_t)hh * 3600ull + (uint64_t)mm * 60ull + (uint64_t)ss;
}

/* Single writer called strictly from root UI context (inside v2_pump). */
static void sync_rtc_anchor_single_writer(void)
{
    uint8_t bcd[7] = {0};
    STOCK_PTR(0x135d4u, rtc_fn)(bcd);
    uint32_t now_u = time_now_us();
    int yr = 2000 + bcd2bin(bcd[0]);
    int mo = bcd2bin(bcd[1]);
    int dy = bcd2bin(bcd[2]);
    if (mo >= 1 && mo <= 12 && dy >= 1 && dy <= 31 &&
        bcd[4] <= 0x23u && bcd[5] <= 0x59u && bcd[6] <= 0x59u) {
        if (!DS->utc_anchored || bcd[6] != DS->utc_last_bcd_sec) {
            uint64_t unix_s = ymd_hms_to_unix_s(yr, mo, dy, bcd2bin(bcd[4]), bcd2bin(bcd[5]), bcd2bin(bcd[6]));
            uint32_t s = DS->utc_seq + 1u;
            STORE(&DS->utc_seq, s);
            DS->utc_base_us = (int64_t)(unix_s * 1000000ull);
            DS->utc_anchor_mono_us = now_u;
            DS->utc_last_bcd_sec = bcd[6];
            DS->utc_anchored = 1u;
            STORE(&DS->utc_seq, s + 1u);
        }
    } else if (!DS->utc_anchored) {
        uint32_t s = DS->utc_seq + 1u;
        STORE(&DS->utc_seq, s);
        DS->utc_base_us = (int64_t)(ymd_hms_to_unix_s(2026, 11, 28, 12, 0, 0) * 1000000ull);
        DS->utc_anchor_mono_us = now_u;
        DS->utc_anchored = 1u;
        STORE(&DS->utc_seq, s + 1u);
    }
}

/* Lock-free reentrant reader: safe from audio(P4), UI(P6), IO(P7), and BG(P8). */
static int time_get_utc_sync(struct fxp_time_sync *out)
{
    if (!out)
        return -1;
    uint64_t base_us = 0u;
    uint32_t anchor_u = 0u;
    int64_t off_us = 0;
    uint8_t src = 0u, lck = 0u;
    for (unsigned tries = 0u; tries < 8u; ++tries) {
        uint32_t s0 = LOAD(&DS->utc_seq);
        if (s0 & 1u)
            continue;
        base_us  = (uint64_t)DS->utc_base_us;
        anchor_u = DS->utc_anchor_mono_us;
        off_us   = DS->utc_offset_us;
        src      = DS->utc_source;
        lck      = DS->utc_locked;
        uint32_t s1 = LOAD(&DS->utc_seq);
        if (s0 == s1)
            break;
    }
    uint32_t now_u = time_now_us();
    uint32_t elapsed_us = now_u - anchor_u;
    int64_t u = (int64_t)base_us + (int64_t)elapsed_us + off_us;
    if (u < 0) u = 0;
    out->utc_us = (uint64_t)u;
    out->mono_us = now_u;
    out->drift_ppb = 0;
    out->source = src;
    out->locked = lck;
    out->reserved[0] = out->reserved[1] = 0u;
    return 0;
}

static int time_adjust_utc_ms(int32_t delta_ms)
{
    uint32_t s = DS->utc_seq + 1u;
    STORE(&DS->utc_seq, s);
    DS->utc_offset_us += (int64_t)delta_ms * 1000ll;
    DS->utc_source = 2u; /* FT8_SYNC */
    DS->utc_locked = 1u;
    STORE(&DS->utc_seq, s + 1u);
    return 0;
}

/* ---- 3-Priority 32-slot UART MAIN Link Queue --------------------------- */

static int tx_link_packet_allowed(const uint8_t pkt[FXP_LINK_BYTES])
{
    if (pkt[1] != FXP_OP_TX_START && pkt[1] != FXP_OP_TX_RENEW)
        return 1;
    const uint8_t lease = LOAD(&DS->tx_lease_state);
    return pkt[4] == DS->link_token && !LOAD(&DS->tx_fault) &&
           lease >= FXP_TX_STATE_REQUESTING && lease <= FXP_TX_STATE_HANG;
}

static void fxp_link_pump(void)
{
    /* Only pump stock proto_send from the UI task (when known) so plugin worker
     * tasks never race stock non-reentrant UART TX state. */
    if (DS->ui_tid != 0u && REG8(0x608bfe10u) != DS->ui_tid)
        return;
    if (__atomic_exchange_n(&DS->link_pumping, 1u, __ATOMIC_ACQUIRE))
        return;
    for (;;) {
        if (REG8(0x607c02bdu) != 0u || REG8(0x608ae2a1u) != 0u ||
            REG8(0x607c02beu) != 0u || REG32(0x607c02d4u) != 0u)
            break;
        uint8_t pkt[FXP_LINK_BYTES];
        int found = 0;
        uint32_t cpsr;
        __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
        if (EXT->link_p0_rd != EXT->link_p0_wr) {
            mem_copy_fast(pkt, EXT->link_p0[EXT->link_p0_rd % FXP_LINK_P0_CAP], sizeof(pkt));
            EXT->link_p0_rd++;
            found = 1;
        } else if (EXT->link_p1_rd != EXT->link_p1_wr) {
            mem_copy_fast(pkt, EXT->link_p1[EXT->link_p1_rd % FXP_LINK_P1_CAP], sizeof(pkt));
            EXT->link_p1_rd++;
            found = 1;
        } else if (EXT->link_p2_rd != EXT->link_p2_wr) {
            mem_copy_fast(pkt, EXT->link_p2[EXT->link_p2_rd % FXP_LINK_P2_CAP], sizeof(pkt));
            EXT->link_p2_rd++;
            found = 1;
        }
        const int send = found && tx_link_packet_allowed(pkt);
        __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
        if (!found)
            break;
        if (send)
            STOCK_PTR(0x14a1cu, proto_send_fn)(pkt, sizeof(pkt));
    }
    STORE(&DS->link_pumping, 0u);
}

static uint8_t ascii_upper(uint8_t c)
{
    return (c >= 'a' && c <= 'z') ? (uint8_t)(c - 0x20u) : c;
}

static int cat_is_cw_tx_cmd(uint8_t c0, uint8_t c1, uint8_t c2, uint8_t c3)
{
    c0 = ascii_upper(c0);
    c1 = ascii_upper(c1);
    if (c0 == 'K' && c1 == 'M')
        return 1;
    if (c0 == 'K' && c1 == 'Y')
        return !(c2 == '0' && c3 == '0');
    if (c0 == 'T' && c1 == 'X')
        return c2 != '0';
    return 0;
}

/* Called with interrupts disabled. Retain the FIFO order of unrelated commands. */
static void drop_cancelled_link_packets(int cw_abort, const uint8_t pkt[FXP_LINK_BYTES])
{
    uint32_t drop_mask = cw_abort ? DS->cat_cw_seq_mask : 0u;
    uint32_t wr = EXT->link_p1_rd;
    for (uint32_t rd = wr; rd != EXT->link_p1_wr; ++rd) {
        const uint8_t *queued = EXT->link_p1[rd % FXP_LINK_P1_CAP];
        const uint8_t op = queued[1];
        int drop = 0;
        if (cw_abort) {
            if (op == FXP_OP_CAT_REQ) {
                const uint8_t fl = queued[3];
                const uint8_t seq = (uint8_t)(fl & FXP_CAT_SEQ_MASK);
                if (fl & FXP_CAT_FLAG_FIRST) {
                    if (cat_is_cw_tx_cmd(queued[4], queued[5], queued[6], queued[7]))
                        drop_mask |= (1u << seq);
                    else
                        drop_mask &= ~(1u << seq);
                }
                if ((drop_mask & (1u << seq)) != 0u)
                    drop = 1;
            }
        } else {
            if ((op == FXP_OP_TX_START || op == FXP_OP_TX_RENEW) && queued[4] == pkt[4])
                drop = 1;
        }
        if (drop)
            continue;
        if (rd != wr)
            mem_copy_fast(EXT->link_p1[wr % FXP_LINK_P1_CAP], queued, FXP_LINK_BYTES);
        ++wr;
    }
    EXT->link_p1_wr = wr;
    if (cw_abort)
        DS->cat_cw_seq_mask = 0u;
}

static void send_fxp_link_pkt_raw(const uint8_t pkt[FXP_LINK_BYTES])
{
    const uint8_t op = pkt[1];
    const uint8_t arg3 = pkt[3];
    const int cw_abort = (op == FXP_OP_CAT_REQ) &&
                         ((arg3 & FXP_CAT_SEQ_MASK) == FXP_CAT_SEQ_ABORT);
    const int tx_stop = op == FXP_OP_TX_STOP;
    const int is_p0 = cw_abort || tx_stop || (op == FXP_OP_MODE_CTRL && arg3 == 0u);
    const int is_p2 = (op == FXP_OP_BEEP);

    if (!is_p0)
        fxp_link_pump();
    uint32_t cpsr;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    if (cw_abort || tx_stop)
        drop_cancelled_link_packets(cw_abort, pkt);
    if (is_p0) {
        if (EXT->link_p0_wr - EXT->link_p0_rd >= FXP_LINK_P0_CAP)
            EXT->link_p0_rd++;
        mem_copy_fast(EXT->link_p0[EXT->link_p0_wr % FXP_LINK_P0_CAP], pkt, FXP_LINK_BYTES);
        EXT->link_p0_wr++;
    } else if (is_p2) {
        if (EXT->link_p2_wr - EXT->link_p2_rd == 0u) {
            mem_copy_fast(EXT->link_p2[EXT->link_p2_wr % FXP_LINK_P2_CAP], pkt, FXP_LINK_BYTES);
            EXT->link_p2_wr++;
        } else {
            uint32_t last_idx = (EXT->link_p2_wr - 1u) % FXP_LINK_P2_CAP;
            if (arg3 == 3u)
                EXT->link_p2[last_idx][3] = 3u;
        }
    } else if (tx_link_packet_allowed(pkt)) {
        if (EXT->link_p1_wr - EXT->link_p1_rd >= FXP_LINK_P1_CAP)
            EXT->link_p1_rd++;
        mem_copy_fast(EXT->link_p1[EXT->link_p1_wr % FXP_LINK_P1_CAP], pkt, FXP_LINK_BYTES);
        EXT->link_p1_wr++;
    }
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
    fxp_link_pump();
}

static void send_fxp_link_pkt(uint8_t op, uint8_t b3, uint32_t w4_7, uint8_t b8)
{
    uint8_t pkt[FXP_LINK_BYTES];
    pkt[0] = FXP_LINK_COMMAND;
    pkt[1] = op;
    pkt[2] = FXP_LINK_MAGIC_B2;
    pkt[3] = b3;
    pkt[4] = (uint8_t)(w4_7 & 0xFFu);
    pkt[5] = (uint8_t)((w4_7 >> 8) & 0xFFu);
    pkt[6] = (uint8_t)((w4_7 >> 16) & 0xFFu);
    pkt[7] = (uint8_t)((w4_7 >> 24) & 0xFFu);
    pkt[8] = b8;
    send_fxp_link_pkt_raw(pkt);
}

/* ---- Radio & SWR Control ----------------------------------------------- */

static uint8_t stock_mode_to_fxp(uint8_t raw)
{
    static const uint8_t tbl[12] = {
        FXP_MODE_LSB, FXP_MODE_USB, FXP_MODE_CW_L, FXP_MODE_CW_U,
        FXP_MODE_AM, FXP_MODE_AM_N, FXP_MODE_FM, FXP_MODE_FM_N,
        FXP_MODE_DATA_L, FXP_MODE_DATA_U, FXP_MODE_C4FM, FXP_MODE_D_FM_N
    };
    return raw < 12u ? tbl[raw] : FXP_MODE_USB;
}

static void radio_get_state(struct fxp_radio_state *out)
{
    if (!out)
        return;
    mem_zero_fast(out, sizeof(*out));
    out->vfo_a_hz = DS->vfo_a_hz ? DS->vfo_a_hz : 14074000ull;
    out->vfo_b_hz = DS->vfo_b_hz ? DS->vfo_b_hz : 7074000ull;
    out->tx_vfo_hz = DS->tx_freq_hz ? DS->tx_freq_hz : (DS->split_enabled ? out->vfo_b_hz : out->vfo_a_hz);
    out->filter_hz = DS->filter_hz ? DS->filter_hz : 2400u;
    const unsigned vfo = STOCK_PTR(0x25838u, unsigned (*)(unsigned, unsigned))(
        REG8(STOCK_UI_LAYOUT), DS->vfo_focus);
    const uint8_t raw_pitch = REG8(STOCK_UI_ADDR + vfo * STOCK_VFO_STRIDE + STOCK_VFO_CW_PITCH);
    out->cw_pitch_hz = (raw_pitch <= 75u) ? (uint16_t)(300u + 10u * raw_pitch) : 700u;
    out->tx_power_deciwatts = DS->tx_power_tenths;
    out->swr_x100 = DS->swr_x100 ? DS->swr_x100 : 110u;
    out->s_dbm = (int16_t)(-127 + (int)(DS->s_meter_raw / 2u));
    out->active_vfo = (uint8_t)vfo;
    out->mode = stock_mode_to_fxp(vfo ? DS->mode_b_raw : DS->mode_a_raw);
    out->s_meter_raw = DS->s_meter_raw;
    out->af_vol = DS->af_vol;
    out->sql_level = DS->sql_level;
    const uint8_t tx = LOAD(&DS->stock_tx);
    const int stock_tx = (tx & STOCK_TX_SEEN) ? (tx & STOCK_TX_ACTIVE) != 0u
                                             : (REG8(STOCK_UI_ADDR + STOCK_STATUS_LEDS) &
                                                (STOCK_TX_LED_A | STOCK_TX_LED_B)) != 0u;
    out->is_tx = stock_tx || DS->tx_phase == FXP_LINK_KEYED;
    out->alc_percent = DS->alc_percent;
    out->vdd_deci_volts = DS->vdd_deci_volts ? DS->vdd_deci_volts : 120u;
    out->tx_inhibited = DS->swr_open ? 1u : 0u;
    out->cw_wpm = DS->cw_wpm ? DS->cw_wpm : 20u;
    out->cw_tx_queued = DS->cw_tx_queued;
    out->split_enabled = DS->split_enabled;
    out->spa_present = DS->spa_present;
    cstr_copy(out->my_call, DS->my_call[0] ? DS->my_call : "N0CALL", sizeof(out->my_call));
    cstr_copy(out->my_grid, "PM01", sizeof(out->my_grid));
}

static uint16_t swr_level_to_x100(unsigned level)
{
    /* Invert the stock MAIN SWR meter curve at its reported breakpoints. */
    static const uint8_t levels[] = { 0, 14, 28, 40, 50, 56, 71, 85, 104, 123, 141, 158, 243 };
    static const uint16_t ratios[] = { 100, 110, 120, 130, 140, 150, 175, 200, 250, 300, 400, 500, 999 };
    for (unsigned i = 1u; i < sizeof(levels); ++i) {
        if (level <= levels[i]) {
            const unsigned span = levels[i] - levels[i - 1u];
            return (uint16_t)(ratios[i - 1u] +
                ((level - levels[i - 1u]) * (ratios[i] - ratios[i - 1u]) + span / 2u) / span);
        }
    }
    return 999u;
}

static int radio_get_tx_meter(uint8_t *power_level, uint16_t *swr_x100)
{
    const uint16_t po = LOAD(&DS->tx_meter_sample[0]);
    const uint16_t swr = LOAD(&DS->tx_meter_sample[1]);
    const uint32_t now = time_now_ms();
    const int have_po = (po & TX_METER_VALID) && now - LOAD(&DS->tx_meter_sample_ms[0]) <= TX_METER_HOLD_MS;
    const int have_swr = (swr & TX_METER_VALID) && now - LOAD(&DS->tx_meter_sample_ms[1]) <= TX_METER_HOLD_MS;
    if (!have_po && !have_swr)
        return 0;
    *power_level = have_po ? (uint8_t)po : 0u;
    *swr_x100 = have_swr ? swr_level_to_x100((uint8_t)swr) : 0u;
    return 1;
}

static void clear_tx_meter_samples(void)
{
    STORE(&DS->tx_meter_sample[0], 0u);
    STORE(&DS->tx_meter_sample[1], 0u);
}

static int rtos_sem_create(int init_cnt, int max_cnt);
static int rtos_sem_wait(int semid, uint32_t timeout_ms);
static int rtos_sem_signal(int semid);
static int rtos_flg_clear(int flgid, uint32_t mask);
static int rtos_flg_wait(int flgid, uint32_t pattern, uint32_t mode,
                         uint32_t *out_ptn, uint32_t timeout_ms);

static int parse_dec_u32(const char *s, size_t n, uint32_t *out)
{
    uint32_t v = 0u;
    for (size_t i = 0u; i < n; ++i) {
        if (s[i] < '0' || s[i] > '9')
            return 0;
        v = v * 10u + (uint32_t)(s[i] - '0');
    }
    *out = v;
    return 1;
}

static void cat_update_local_cache(const char *cmd, size_t len)
{
    const uint8_t c0 = ascii_upper((uint8_t)cmd[0]);
    const uint8_t c1 = ascii_upper((uint8_t)cmd[1]);
    uint32_t val = 0u;
    if (c0 == 'F' && (c1 == 'A' || c1 == 'B') && len == 12u && parse_dec_u32(cmd + 2, 9u, &val)) {
        if (c1 == 'A') {
            DS->vfo_a_hz = val;
            if (!DS->split_enabled)
                DS->tx_freq_hz = val;
        } else {
            DS->vfo_b_hz = val;
            if (DS->split_enabled)
                DS->tx_freq_hz = val;
        }
    } else if (c0 == 'F' && c1 == 'T' && len == 4u && (cmd[2] == '0' || cmd[2] == '1')) {
        DS->split_enabled = (cmd[2] == '1') ? 1u : 0u;
        DS->tx_freq_hz = DS->split_enabled ? DS->vfo_b_hz : DS->vfo_a_hz;
    } else if (c0 == 'K' && c1 == 'S' && len == 6u && parse_dec_u32(cmd + 2, 3u, &val)) {
        if (val >= 4u && val <= 60u)
            DS->cw_wpm = (uint8_t)val;
    } else if (c0 == 'K' && c1 == 'Y' && len >= 5u) {
        if (len == 5u && cmd[2] == '0' && cmd[3] == '0') {
            DS->cw_tx_queued = 0u;
        } else {
            clear_tx_meter_samples();
            DS->cw_tx_queued = 1u;
        }
    } else if (c0 == 'T' && c1 == 'X' && len == 4u) {
        DS->cw_tx_queued = (cmd[2] != '0') ? 1u : 0u;
    }
}

static int radio_cat_cmd(const char *cmd, char *resp_out, size_t resp_cap, uint32_t timeout_ms)
{
    if (!cmd)
        return -3;
    if (resp_out != NULL && resp_cap == 0u)
        return -3;
    const size_t len = cstr_len(cmd);
    if (len < 3u || len > FXP_CAT_MAX_REQ || cmd[len - 1u] != ';')
        return -3;
    for (size_t i = 0u; i < len - 1u; ++i) {
        const uint8_t ch = (uint8_t)cmd[i];
        if (ch < 0x20u || ch >= 0x7Fu || ch == ';')
            return -3;
    }

    const int want_resp = (resp_out != NULL);
    const uint32_t wait_ms = timeout_ms ? timeout_ms : 200u;

    /* Only touch NORTi sem/flg when the stock RTOS app pool is active. */
    if ((int32_t)REG32(0x607C50BCu) > 0) {
        if (DS->cat_semid <= 0) {
            int sid = rtos_sem_create(1, 1);
            if (sid > 0)
                DS->cat_semid = sid;
        }
        if (want_resp && DS->cat_flgid <= 0) {
            const struct fxp_cflg_params p = { 0u, 0u, "fxp-cat" };
            int fid = STOCK_PTR(0x77eb8u, cre_flg_fn)(0u, &p);
            if (fid > 0)
                DS->cat_flgid = fid;
        }
    }

    int locked = 0;
    if (DS->cat_semid > 0) {
        if (rtos_sem_wait(DS->cat_semid, want_resp ? wait_ms : 50u) != 0)
            return -2;
        locked = 1;
    }

    cat_update_local_cache(cmd, len);

    const uint8_t seq = (uint8_t)((DS->cat_next_seq % 30u) + 1u);
    DS->cat_next_seq = seq;

    const int is_cw = cat_is_cw_tx_cmd((uint8_t)cmd[0], (uint8_t)cmd[1],
                                       (uint8_t)cmd[2], (len > 3u) ? (uint8_t)cmd[3] : 0u);
    uint32_t cpsr;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    if (is_cw)
        DS->cat_cw_seq_mask |= (1u << seq);
    else
        DS->cat_cw_seq_mask &= ~(1u << seq);
    if (want_resp) {
        DS->cat_wait_seq = seq;
        DS->cat_resp_len = 0u;
        DS->cat_resp_err = 0u;
        STORE(&DS->cat_resp_done, 0u);
        STORE(&DS->cat_wait_active, 1u);
    }
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
    if (want_resp && DS->cat_flgid > 0)
        rtos_flg_clear(DS->cat_flgid, 0u);

    for (size_t off = 0u; off < len; off += FXP_CAT_CHUNK_BYTES) {
        uint8_t pkt[FXP_LINK_BYTES];
        uint8_t flags = seq;
        if (off == 0u)
            flags |= FXP_CAT_FLAG_FIRST;
        if (off + FXP_CAT_CHUNK_BYTES >= len) {
            flags |= FXP_CAT_FLAG_EXEC;
            if (want_resp)
                flags |= FXP_CAT_FLAG_WANT_RESP;
        }
        pkt[0] = FXP_LINK_COMMAND;
        pkt[1] = FXP_OP_CAT_REQ;
        pkt[2] = FXP_LINK_MAGIC_B2;
        pkt[3] = flags;
        for (size_t i = 0u; i < FXP_CAT_CHUNK_BYTES; ++i)
            pkt[4u + i] = (off + i < len) ? (uint8_t)cmd[off + i] : 0u;
        send_fxp_link_pkt_raw(pkt);
    }

    if (!want_resp) {
        if (locked)
            rtos_sem_signal(DS->cat_semid);
        return 0;
    }

    const uint32_t start_ms = time_now_ms();
    const uint32_t deadline = start_ms + wait_ms;
    uint32_t stuck_polls = 0u;
    uint32_t last_seen_ms = start_ms;
    while (!LOAD(&DS->cat_resp_done)) {
        fxp_link_pump();
        if (LOAD(&DS->cat_resp_done))
            break;
        const uint32_t now = time_now_ms();
        if ((int32_t)(now - deadline) >= 0)
            break;
        if (DS->cat_flgid > 0) {
            uint32_t rem = deadline - now;
            if (rem > 20u)
                rem = 20u;
            rtos_flg_wait(DS->cat_flgid, 1u, FXP_FLG_WAIT_CLR, NULL, rem);
        } else {
            if (now == last_seen_ms) {
                if (++stuck_polls >= 64u)
                    break;
            } else {
                last_seen_ms = now;
                stuck_polls = 0u;
            }
        }
    }

    uint8_t done = 0u, err = 0u, rlen = 0u;
    char local_resp[FXP_CAT_MAX_RESP + 1u];
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    done = DS->cat_resp_done;
    err = DS->cat_resp_err;
    rlen = DS->cat_resp_len;
    if (rlen > FXP_CAT_MAX_RESP)
        rlen = FXP_CAT_MAX_RESP;
    if (done && !err && rlen > 0u)
        mem_copy_fast(local_resp, DS->cat_resp_buf, rlen);
    STORE(&DS->cat_wait_active, 0u);
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");

    if (locked)
        rtos_sem_signal(DS->cat_semid);

    if (!done) {
        resp_out[0] = '\0';
        return -2;
    }
    if (err) {
        resp_out[0] = '\0';
        return -1;
    }
    size_t copy_n = (rlen < resp_cap - 1u) ? (size_t)rlen : (resp_cap - 1u);
    if (copy_n > 0u)
        mem_copy_fast(resp_out, local_resp, copy_n);
    resp_out[copy_n] = '\0';
    return (int)copy_n;
}

static void radio_cw_abort(void)
{
    DS->cw_tx_queued = 0u;
    static const uint8_t pkt_ky[FXP_LINK_BYTES] = {
        FXP_LINK_COMMAND, FXP_OP_CAT_REQ, FXP_LINK_MAGIC_B2,
        (uint8_t)(FXP_CAT_FLAG_FIRST | FXP_CAT_FLAG_EXEC | FXP_CAT_SEQ_ABORT),
        'K', 'Y', '0', '0', ';'
    };
    static const uint8_t pkt_tx[FXP_LINK_BYTES] = {
        FXP_LINK_COMMAND, FXP_OP_CAT_REQ, FXP_LINK_MAGIC_B2,
        (uint8_t)(FXP_CAT_FLAG_FIRST | FXP_CAT_FLAG_EXEC | FXP_CAT_SEQ_ABORT),
        'T', 'X', '0', ';', 0u
    };
    uint32_t cpsr;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    drop_cancelled_link_packets(1, pkt_ky);
    for (int k = 0; k < 2; ++k) {
        if (EXT->link_p0_wr - EXT->link_p0_rd >= FXP_LINK_P0_CAP)
            EXT->link_p0_rd++;
        mem_copy_fast(EXT->link_p0[EXT->link_p0_wr % FXP_LINK_P0_CAP],
                      k == 0 ? pkt_ky : pkt_tx, FXP_LINK_BYTES);
        EXT->link_p0_wr++;
    }
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
    fxp_link_pump();
}

static uint16_t raw_swr_to_x100(uint8_t raw_swr)
{
    const uint32_t s = STOCK_PTR(0x61ac0u, uint32_t (*)(uint32_t))((uint32_t)raw_swr);
    const uint32_t y = (s * 0xCCCDu) >> 16;
    static const uint16_t ticks_y[6]    = { 0u,  31u,  49u,  72u,  94u, 144u };
    static const uint16_t ticks_x100[6] = { 100u, 150u, 200u, 300u, 500u, 999u };
    if (y >= 144u)
        return 999u;
    for (unsigned i = 0u; i < 5u; ++i) {
        if (y <= ticks_y[i + 1u]) {
            const uint32_t dy = y - ticks_y[i];
            const uint32_t span_y = ticks_y[i + 1u] - ticks_y[i];
            const uint32_t span_v = ticks_x100[i + 1u] - ticks_x100[i];
            return (uint16_t)(ticks_x100[i] + (dy * span_v + (span_y / 2u)) / span_y);
        }
    }
    return 999u;
}

static uint64_t decode_swr_bcd_hz(const volatile uint8_t *bcd5)
{
    uint64_t hz = 0u;
    for (unsigned i = 0u; i < 5u; ++i) {
        const uint8_t b = bcd5[i];
        const unsigned hi = (b >> 4) & 0x0Fu;
        const unsigned lo = b & 0x0Fu;
        if (hi > 9u || lo > 9u)
            return 0u;
        hz = hz * 100u + hi * 10u + lo;
    }
    return hz;
}

static int radio_swr_start(uint8_t span_idx)
{
    DS->swr_span = span_idx & 3u;
    DS->swr_owned = 1u;
    DS->swr_closing = 0u;
    mem_zero_fast(EXT->swr_latched, sizeof(EXT->swr_latched));
    ((volatile uint8_t *)STOCK_UI_ADDR)[0x61u] = 0u;
    send_fxp_link_pkt(FXP_OP_SWR_CTRL, 2u, (uint32_t)(span_idx & 3u), 0u);
    return 0;
}

static int radio_swr_stop(void)
{
    send_fxp_link_pkt(FXP_OP_SWR_CTRL, 3u, 0u, 0u);
    return 0;
}

static int radio_swr_close(void)
{
    DS->swr_owned = 0u;
    DS->swr_closing = 1u;
    DS->swr_closing_until_ms = time_now_ms() + 1000u;
    send_fxp_link_pkt(FXP_OP_SWR_CTRL, 0u, 0u, 0u);
    return 0;
}

static int radio_swr_poll(struct fxp_swr_status *out)
{
    if (!out)
        return -1;
    mem_zero_fast(out, sizeof(*out));
    const volatile uint8_t *sui = (const volatile uint8_t *)STOCK_UI_ADDR;
    out->hw_open = (sui[0x6Cu] == 0xEDu) ? 1u : 0u;
    out->span_idx = DS->swr_span;
    out->center_hz = DS->vfo_a_hz ? DS->vfo_a_hz : 14074000ull;

    if (sui[0x5Eu] == 0xFFu && sui[0x5Fu] == 0x53u && sui[0x60u] == 3u &&
        sui[0x61u] <= 2u && sui[0x62u] <= 100u && sui[0x68u] != 0u) {
        const uint8_t state = sui[0x61u];
        const uint8_t point = sui[0x62u];
        const uint8_t err_or_raw = sui[0x69u];
        const uint8_t flags = sui[0x6Au];
        out->state = state;
        out->point = point;
        const uint64_t bcd_hz = decode_swr_bcd_hz(sui + 0x63u);
        if (bcd_hz >= 100000ull)
            out->center_hz = bcd_hz;
        if (flags & 0x04u)
            out->error_code = err_or_raw;
        else if ((flags & 0x02u) && point <= 100u)
            EXT->swr_latched[point] = (flags & 0x01u) ? raw_swr_to_x100(err_or_raw) : 999u;
    }
    mem_copy_fast(out->vswr_x100, EXT->swr_latched, sizeof(out->vswr_x100));
    return 0;
}

/* ---- Direct Audio DMA Ring & TX Lease PA Fuse -------------------------- */

static int stock_audio_busy(void)
{
    return REG8(0x607C0091u) || REG8(0x607C0092u) ||
           REG8(0x607C07C2u) || REG8(0x607C07C3u) || REG8(0x607C07C4u);
}

static inline int16_t clamp_i16(int32_t v)
{
    if (v > 32767) return 32767;
    if (v < -32768) return -32768;
    return (int16_t)v;
}

static void tx_dma_reset(void)
{
    STORE(&DS->tx_dma_state, 0u);
    STORE(&DS->tx_rd, 0u);
    STORE(&DS->tx_wr, 0u);
    STORE(&DS->tx_borrowed, NULL);
    DS->tx_accum_cnt = 0u;
    DS->tx_closing = 0u;
    DS->resamp_phase_fp = 0u;
    DS->tx_prev_samp = 0;
    mem_zero_fast(EXT->tx_hb_hist, sizeof(EXT->tx_hb_hist));
}

static int audio_set_sample_rate(uint32_t hz)
{
    if (hz != 8000u && hz != 12000u && hz != 16000u)
        return -1;
    DS->sample_rate_hz = hz;
    DS->resamp_phase_fp = 0u;
    DS->tx_prev_samp = 0;
    mem_zero_fast(EXT->rx_hb_hist, sizeof(EXT->rx_hb_hist));
    mem_zero_fast(EXT->tx_hb_hist, sizeof(EXT->tx_hb_hist));
    EXT->rx_hb_phase = 0u;
    return 0;
}

static void audio_rx_enable(int enabled, int notify_flgid, uint32_t notify_bit)
{
    if (enabled) {
        mem_zero_fast(EXT->rx_hb_hist, sizeof(EXT->rx_hb_hist));
        EXT->rx_hb_phase = 0u;
    }
    DS->rx_notify_flgid = notify_flgid;
    DS->rx_notify_bit = notify_bit ? notify_bit : 1u;
    STORE(&DS->rx_enabled, enabled ? 1u : 0u);
}

/* 23-tap Kaiser (beta=6.0) Half-band FIR Q15 odd-offset taps (center = 16384 = 0.5).
 * Passband 0..3.2 kHz ripple < 0.06 dB, stopband 4.8..8.0 kHz rejection > 65 dB. */
enum {
    HB23_C1  =  10192,
    HB23_C3  =  -2825,
    HB23_C5  =   1151,
    HB23_C7  =   -434,
    HB23_C9  =    122,
    HB23_C11 =    -14,
};

static size_t audio_rx_read(int16_t *pcm_out, size_t max_samples,
                            uint32_t *out_first_sample, uint32_t *out_irq_us)
{
    if (!pcm_out || max_samples == 0u)
        return 0u;
    const uint32_t rd = LOAD(&DS->rx_rd);
    if (rd == LOAD(&DS->rx_wr))
        return 0u;
    const struct fxp_rx_slot *s = &AD->rx_slots[rd % FXP_RX_SLOTS];
    const uint32_t rate = DS->sample_rate_hz ? DS->sample_rate_hz : 16000u;
    size_t out_n = 0u;
    uint32_t fs_out = s->first_sample;

    if (rate == 16000u) {
        out_n = s->count;
        if (out_n > max_samples) out_n = max_samples;
        mem_copy_fast(pcm_out, s->pcm, out_n * sizeof(int16_t));
    } else if (rate == 8000u) {
        /* Continuous stateful 23-tap Half-band FIR 2:1 decimator across DMA frames. */
        const size_t cnt = (s->count <= FXP_RX_MAX_SAMPLES) ? s->count : FXP_RX_MAX_SAMPLES;
        int16_t *w = EXT->rx_hb_work;
        mem_copy_fast(w, EXT->rx_hb_hist, 22u * sizeof(int16_t));
        mem_copy_fast(w + 22u, s->pcm, cnt * sizeof(int16_t));
        size_t c = 11u + (size_t)(EXT->rx_hb_phase & 1u);
        const size_t lim = 11u + cnt;
        while (c < lim && out_n < max_samples) {
            int32_t acc = ((int32_t)w[c] << 14)
                + HB23_C1  * ((int32_t)w[c - 1u]  + (int32_t)w[c + 1u])
                + HB23_C3  * ((int32_t)w[c - 3u]  + (int32_t)w[c + 3u])
                + HB23_C5  * ((int32_t)w[c - 5u]  + (int32_t)w[c + 5u])
                + HB23_C7  * ((int32_t)w[c - 7u]  + (int32_t)w[c + 7u])
                + HB23_C9  * ((int32_t)w[c - 9u]  + (int32_t)w[c + 9u])
                + HB23_C11 * ((int32_t)w[c - 11u] + (int32_t)w[c + 11u]);
            pcm_out[out_n++] = clamp_i16((acc + 16384) >> 15);
            c += 2u;
        }
        EXT->rx_hb_phase = (uint8_t)((c - lim) & 1u);
        mem_copy_fast(EXT->rx_hb_hist, w + cnt, 22u * sizeof(int16_t));
        fs_out = s->first_sample >> 1;
    } else {
        out_n = (s->count * 3u) / 4u;
        if (out_n > max_samples) out_n = max_samples;
        uint32_t fp = 0u;
        const uint32_t step = (16000u << 12) / 12000u;
        size_t k = 0u;
        for (; k < out_n; ++k) {
            size_t idx = (size_t)(fp >> 12);
            if (idx + 1u >= s->count) break;
            int32_t a = s->pcm[idx];
            int32_t b = s->pcm[idx + 1u];
            int32_t f = (int32_t)(fp & 0xFFFu);
            pcm_out[k] = (int16_t)(a + (((b - a) * f) >> 12));
            fp += step;
        }
        out_n = k;
        fs_out = (s->first_sample * 3u) / 4u;
    }
    if (out_first_sample) *out_first_sample = fs_out;
    if (out_irq_us)       *out_irq_us = s->capture_us;
    STORE(&DS->rx_rd, rd + 1u);
    return out_n;
}

static int audio_tx_available(void)
{
    if (!DS->vram_owned || DS->swr_open || stock_audio_busy())
        return 0;
    if ((LOAD(&DS->mode_report) & FXP_LINK_MODE_MASK) != FXP_LINK_MODE_FXP)
        return 0;
    uint8_t st = LOAD(&DS->tx_lease_state);
    if (st != FXP_TX_STATE_IDLE || LOAD(&DS->tx_borrowed) != NULL)
        return 0;
    return (DS->rf_status == 0u || LOAD(&DS->tx_phase) == FXP_LINK_IDLE);
}

static void send_tx_start_pkt(void)
{
    uint32_t sec = (DS->tx_lease_ms + 999u) / 1000u;
    if (sec == 0u) sec = 15u;
    if (sec > FXP_LINK_MAX_LEASE_S) sec = FXP_LINK_MAX_LEASE_S;
    const uint32_t now = time_now_ms();
    DS->tx_key_req_ms = now;
    DS->tx_lease_until_ms = now + sec * 1000u;
    DS->tx_high_swr_ms = 0u;
    uint8_t expected = FXP_TX_STATE_ARMED;
    if (!__atomic_compare_exchange_n(&DS->tx_lease_state, &expected, FXP_TX_STATE_REQUESTING,
                                     0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return;
    const uint8_t rev_mode = (uint8_t)(LOAD(&DS->mode_report) & ~FXP_LINK_SPA);
    send_fxp_link_pkt(FXP_OP_TX_START, rev_mode, DS->link_token, (uint8_t)sec);
}

static int audio_tx_start(const struct fxp_tx_params *params, int notify_flgid, uint32_t notify_bit)
{
    if (!audio_tx_available())
        return -1;
    clear_tx_meter_samples();
    tx_dma_reset();
    DS->swr_x100 = 100u;
    STORE(&DS->tx_fault, 0u);
    DS->tx_notify_flgid = notify_flgid;
    DS->tx_notify_bit = notify_bit ? notify_bit : 2u;
    STORE(&DS->tx_dma_state, 1u);
    DS->link_token = (uint8_t)(((DS->rf_status ? DS->tx_status_token : DS->link_token) + 1u) & FXP_LINK_TOKEN_MASK);
    DS->tx_started_by_us = 1u;
    STORE(&DS->tx_closing, 0u);
    DS->tx_hang_ms = params ? params->hang_ms : 0u;
    DS->tx_lease_ms = (params && params->max_lease_ms) ? params->max_lease_ms : 30000u;
    DS->tx_swr_limit = (params && params->max_swr_x100) ? params->max_swr_x100 : 300u;
    DS->tx_ptt_lead_ms = (params && params->ptt_lead_ms) ? params->ptt_lead_ms : 40u;
    DS->tx_target_utc_us = params ? params->target_utc_us : 0ull;
    STORE(&DS->tx_lease_state, FXP_TX_STATE_ARMED);

    if (DS->tx_target_utc_us > 0ull) {
        struct fxp_time_sync ts;
        time_get_utc_sync(&ts);
        uint64_t lead_us = (uint64_t)DS->tx_ptt_lead_ms * 1000ull;
        if (DS->tx_target_utc_us > ts.utc_us + lead_us)
            return 0;
    }
    send_tx_start_pkt();
    return 0;
}

static int submit_tx_frame(const int16_t *pcm, size_t samples)
{
    const uint32_t wr = LOAD(&DS->tx_wr);
    if (!(LOAD(&DS->tx_dma_state) & 1u) || wr - LOAD(&DS->tx_rd) >= FXP_TX_SLOTS)
        return 0;
    struct fxp_tx_frame *f = &AD->tx_frames[wr % FXP_TX_SLOTS];
    f->words[0] = (uint16_t)samples;
    f->words[1] = 0x1234u;
    for (size_t i = 0u; i < samples; ++i)
        f->words[2u + i] = (uint16_t)pcm[i];
    for (size_t i = 2u + samples; i < FXP_TX_FRAME_BYTES / sizeof(uint16_t); ++i)
        f->words[i] = 0u;
    STOCK_PTR(0x2fa8u, cache_op_fn)(f, sizeof(*f));
    STORE(&DS->tx_wr, wr + 1u);
    return 1;
}

static size_t push_tx_pcm_16k(const int16_t *pcm_16k, size_t samples)
{
    size_t consumed = 0u;
    while (consumed < samples) {
        const size_t space = FXP_TX_SAMPLES - DS->tx_accum_cnt;
        const size_t take = (samples - consumed) < space ? (samples - consumed) : space;
        for (size_t i = 0u; i < take; ++i)
            AD->tx_accum[DS->tx_accum_cnt++] = pcm_16k[consumed + i];
        consumed += take;
        if (DS->tx_accum_cnt == FXP_TX_SAMPLES) {
            if (!submit_tx_frame(AD->tx_accum, FXP_TX_SAMPLES))
                break;
            DS->tx_accum_cnt = 0u;
        }
    }
    return consumed;
}

static size_t audio_tx_space(void)
{
    uint8_t st = LOAD(&DS->tx_lease_state);
    if (st != FXP_TX_STATE_KEYED || LOAD(&DS->tx_closing) || LOAD(&DS->tx_fault))
        return 0u;
    uint32_t used = LOAD(&DS->tx_wr) - LOAD(&DS->tx_rd);
    if (used >= FXP_TX_SLOTS)
        return 0u;
    size_t free_16k = (FXP_TX_SLOTS - used) * FXP_TX_SAMPLES - DS->tx_accum_cnt;
    uint32_t rate = DS->sample_rate_hz ? DS->sample_rate_hz : 16000u;
    return (free_16k * rate) / 16000u;
}

static size_t audio_tx_write(const int16_t *pcm, size_t samples)
{
    if (!pcm || samples == 0u || LOAD(&DS->tx_lease_state) != FXP_TX_STATE_KEYED)
        return 0u;
    const uint32_t rate = DS->sample_rate_hz ? DS->sample_rate_hz : 16000u;
    size_t max_in = audio_tx_space();
    if (max_in == 0u)
        return 0u;
    if (samples > max_in) samples = max_in;
    if (rate == 16000u)
        return push_tx_pcm_16k(pcm, samples);

    size_t written = 0u;
    if (rate == 8000u) {
        /* Continuous stateful 23-tap Half-band FIR 1:2 interpolator (flat to 3.2 kHz, >65 dB image rej). */
        int16_t *h = EXT->tx_hb_hist;
        for (; written < samples; ++written) {
            int16_t nxt = pcm[written];
            int16_t y0 = h[6];
            int32_t acc = HB23_C1  * ((int32_t)h[6]  + (int32_t)h[7])
                        + HB23_C3  * ((int32_t)h[5]  + (int32_t)h[8])
                        + HB23_C5  * ((int32_t)h[4]  + (int32_t)h[9])
                        + HB23_C7  * ((int32_t)h[3]  + (int32_t)h[10])
                        + HB23_C9  * ((int32_t)h[2]  + (int32_t)h[11])
                        + HB23_C11 * ((int32_t)h[1]  + (int32_t)nxt);
            int16_t pair[2] = { y0, clamp_i16((acc + 8192) >> 14) };
            if (push_tx_pcm_16k(pair, 2u) < 2u)
                break;
            for (unsigned j = 0u; j < 11u; ++j)
                h[j] = h[j + 1u];
            h[11] = nxt;
        }
        return written;
    }

    const uint32_t step = (rate << 12) / 16000u;
    for (; written < samples; ++written) {
        int16_t cur = pcm[written];
        while (DS->resamp_phase_fp < 4096u) {
            int32_t a = DS->tx_prev_samp;
            int32_t b = cur;
            int32_t f = (int32_t)DS->resamp_phase_fp;
            int16_t out_s = (int16_t)(a + (((b - a) * f) >> 12));
            if (push_tx_pcm_16k(&out_s, 1u) < 1u)
                return written;
            DS->resamp_phase_fp += step;
        }
        DS->resamp_phase_fp -= 4096u;
        DS->tx_prev_samp = cur;
    }
    return written;
}

static void begin_tx_stop_drain(void)
{
    const uint32_t now = time_now_ms();
    uint32_t cpsr;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    const uint8_t lease = LOAD(&DS->tx_lease_state);
    const int stopping = lease >= FXP_TX_STATE_ARMED && lease <= FXP_TX_STATE_HANG;
    if (stopping) {
        __atomic_fetch_and(&DS->tx_dma_state, ~1u, __ATOMIC_ACQ_REL);
        DS->tx_stop_start_ms = now;
        DS->tx_stop_retry_ms = now;
        STORE(&DS->tx_lease_state, FXP_TX_STATE_DRAINING);
    }
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
    if (stopping)
        send_fxp_link_pkt(FXP_OP_TX_STOP, 0u, DS->link_token, 0u);
}

static int audio_tx_end(void)
{
    const uint8_t st = LOAD(&DS->tx_lease_state);
    if (st == FXP_TX_STATE_ARMED || st == FXP_TX_STATE_REQUESTING || LOAD(&DS->tx_fault))
        begin_tx_stop_drain();
    else if (st == FXP_TX_STATE_KEYED)
        STORE(&DS->tx_closing, 1u);
    return 0;
}

static void audio_tx_abort(void)
{
    begin_tx_stop_drain();
}

static int audio_tx_state(void)
{
    return LOAD(&DS->tx_fault) ? FXP_TX_STATE_FAULT : (int)LOAD(&DS->tx_lease_state);
}

static void audio_get_stream_info(struct fxp_audio_info *out)
{
    if (!out)
        return;
    out->sample_rate_hz = DS->sample_rate_hz ? DS->sample_rate_hz : 16000u;
    out->rx_total_samples = LOAD(&DS->rx_total_samples);
    out->rx_dropped_samples = LOAD(&DS->rx_dropped_samples);
    out->tx_underruns = LOAD(&DS->tx_underruns);
    uint32_t rx_q = LOAD(&DS->rx_wr) - LOAD(&DS->rx_rd);
    uint32_t tx_used = LOAD(&DS->tx_wr) - LOAD(&DS->tx_rd);
    out->rx_ring_avail_slots = (uint16_t)rx_q;
    out->tx_ring_free_samples = (uint16_t)(tx_used < FXP_TX_SLOTS ? (FXP_TX_SLOTS - tx_used) * FXP_TX_SAMPLES : 0u);
}

static void scope_rx_enable(int enabled, int notify_flgid, uint32_t notify_bit)
{
    DS->scope_notify_flgid = notify_flgid;
    DS->scope_notify_bit = notify_bit ? notify_bit : 1u;
    if (!enabled) {
        STORE(&DS->scope_enabled, 0u);
        return;
    }
    STORE(&DS->scope_rd, LOAD(&DS->scope_wr));
    STORE(&DS->scope_enabled, 1u);
}

static int scope_rx_read(struct fxp_scope_frame *out)
{
    if (!out)
        return 0;
    const uint32_t rd = LOAD(&DS->scope_rd);
    if (rd == LOAD(&DS->scope_wr))
        return 0;
    const struct fxp_scope_frame *s = &AD->scope_slots[rd % FXP_SCOPE_SLOTS];
    mem_copy_fast(out, s, sizeof(*out));
    STORE(&DS->scope_rd, rd + 1u);
    return 1;
}

static void scope_get_info(uint32_t *out_total_frames, uint32_t *out_dropped_frames)
{
    if (out_total_frames)
        *out_total_frames = LOAD(&DS->scope_total_frames);
    if (out_dropped_frames)
        *out_dropped_frames = LOAD(&DS->scope_dropped_frames);
}

static void fxp_tx_service(void)
{
    const uint8_t lease = LOAD(&DS->tx_lease_state);
    if (lease == FXP_TX_STATE_IDLE)
        return;

    const uint32_t now = time_now_ms();
    if (lease <= FXP_TX_STATE_HANG && LOAD(&DS->tx_fault)) {
        begin_tx_stop_drain();
        return;
    }
    if (lease == FXP_TX_STATE_ARMED) {
        struct fxp_time_sync ts;
        time_get_utc_sync(&ts);
        uint64_t lead_us = (uint64_t)DS->tx_ptt_lead_ms * 1000ull;
        if (ts.utc_us + lead_us >= DS->tx_target_utc_us)
            send_tx_start_pkt();
        return;
    }

    if (lease == FXP_TX_STATE_REQUESTING) {
        if ((DS->rf_status != 0u && DS->tx_phase == FXP_LINK_KEYED && DS->tx_status_token == DS->link_token) ||
            (DS->rf_status == 0u && (int32_t)(now - DS->tx_key_req_ms) >= 120)) {
            uint8_t expected = FXP_TX_STATE_REQUESTING;
            if (__atomic_compare_exchange_n(&DS->tx_lease_state, &expected, FXP_TX_STATE_KEYED,
                                            0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) &&
                DS->tx_notify_flgid > 0)
                STOCK_PTR(0x7a1e0u, set_flg_fn)((uint32_t)DS->tx_notify_flgid, DS->tx_notify_bit);
        } else if ((int32_t)(now - DS->tx_key_req_ms) >= 600) {
            STORE(&DS->tx_fault, 1u);
            begin_tx_stop_drain();
        }
        return;
    }

    if (lease == FXP_TX_STATE_KEYED || lease == FXP_TX_STATE_HANG) {
        if (DS->rf_status != 0u && (DS->tx_phase != FXP_LINK_KEYED || DS->tx_status_token != DS->link_token)) {
            STORE(&DS->tx_fault, 2u);
            begin_tx_stop_drain();
            return;
        }
        if (DS->swr_x100 > DS->tx_swr_limit) {
            if (!DS->tx_high_swr_ms)
                DS->tx_high_swr_ms = now;
            else if ((int32_t)(now - DS->tx_high_swr_ms) >= 300) {
                STORE(&DS->tx_fault, 3u);
                begin_tx_stop_drain();
                return;
            }
        } else {
            DS->tx_high_swr_ms = 0u;
        }

        if (lease == FXP_TX_STATE_HANG && (int32_t)(now - DS->tx_hang_until_ms) >= 0) {
            begin_tx_stop_drain();
            return;
        }

        if (lease == FXP_TX_STATE_KEYED && LOAD(&DS->tx_closing)) {
            if (DS->tx_accum_cnt > 0u) {
                while (DS->tx_accum_cnt < FXP_TX_SAMPLES)
                    AD->tx_accum[DS->tx_accum_cnt++] = 0;
                if (submit_tx_frame(AD->tx_accum, FXP_TX_SAMPLES))
                    DS->tx_accum_cnt = 0u;
            }
            if (DS->tx_accum_cnt == 0u &&
                !(LOAD(&DS->tx_dma_state) & 2u) &&
                LOAD(&DS->tx_rd) == LOAD(&DS->tx_wr)) {
                if (!DS->tx_hang_ms) {
                    begin_tx_stop_drain();
                    return;
                }
                DS->tx_hang_until_ms = now + DS->tx_hang_ms;
                uint8_t expected = FXP_TX_STATE_KEYED;
                __atomic_compare_exchange_n(&DS->tx_lease_state, &expected, FXP_TX_STATE_HANG,
                                            0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
            }
        }

        int32_t rem = (int32_t)(DS->tx_lease_until_ms - now);
        int32_t thresh = (int32_t)(DS->tx_lease_ms / 2u);
        if (thresh < 5000) thresh = 5000;
        if (rem <= thresh) {
            uint32_t sec = (DS->tx_lease_ms + 999u) / 1000u;
            if (sec == 0u) sec = 15u;
            if (sec > FXP_LINK_MAX_LEASE_S) sec = FXP_LINK_MAX_LEASE_S;
            DS->tx_lease_until_ms = now + sec * 1000u;
            send_fxp_link_pkt(FXP_OP_TX_RENEW, 0u, DS->link_token, (uint8_t)sec);
        }
        return;
    }

    if (lease == FXP_TX_STATE_DRAINING) {
        if (LOAD(&DS->tx_borrowed) == NULL &&
            (DS->rf_status == 0u || DS->tx_phase == FXP_LINK_IDLE || (int32_t)(now - DS->tx_stop_start_ms) >= 1000)) {
            tx_dma_reset();
            DS->tx_started_by_us = 0u;
            STORE(&DS->tx_closing, 0u);
            DS->tx_cooldown_until_ms = now + FXP_TX_COOLDOWN_MS;
            STORE(&DS->tx_lease_state, FXP_TX_STATE_COOLDOWN);
        } else if ((int32_t)(now - DS->tx_stop_retry_ms) >= 200) {
            DS->tx_stop_retry_ms = now;
            send_fxp_link_pkt(FXP_OP_TX_STOP, 0u, DS->link_token, 0u);
        }
        return;
    }

    if (lease == FXP_TX_STATE_COOLDOWN && (int32_t)(now - DS->tx_cooldown_until_ms) >= 0) {
        STORE(&DS->tx_fault, 0u);
        STORE(&DS->tx_lease_state, FXP_TX_STATE_IDLE);
    }
}

/* ---- Direct FatFs with Single Reentrancy Semaphore --------------------- */

static int app_pool_ready(void)
{
    return (int32_t)REG32(0x607C50BCu) > 0 || STOCK_PTR(0x7703cu, int (*)(void))() == 0;
}

static void fs_lock(void)
{
    if (DS->fs_semid <= 0) {
        const struct fxp_csem_params p = { 0u, 1, 1, "fxp-fs" };
        int sid = STOCK_PTR(0x78de8u, cre_sem_fn)(0u, &p);
        if (sid > 0) DS->fs_semid = sid;
    }
    if (DS->fs_semid > 0)
        STOCK_PTR(0x7be8cu, twai_sem_fn)((uint32_t)DS->fs_semid, -1);
}

static void fs_unlock(void)
{
    if (DS->fs_semid > 0)
        STOCK_PTR(0x7a4c8u, sig_sem_fn)((uint32_t)DS->fs_semid);
}

static void ensure_sd_dir_tree_locked(const char *path)
{
    if (!path || STOCK_PTR(0x3cc0u, sd_absent_fn)())
        return;
    char buf[96];
    cstr_copy(buf, path, sizeof(buf));
    for (size_t i = 3u; buf[i]; ++i) {
        if (buf[i] == '\\' || buf[i] == '/') {
            char saved = buf[i];
            buf[i] = '\0';
            STOCK_PTR(0x74c24u, fat_mkdir_fn)(buf);
            buf[i] = saved;
        }
    }
}

static int close_file_retry_locked(void *f)
{
    for (int tries = 0; tries < 4; ++tries) {
        if (STOCK_PTR(0x69e90u, fat_close_fn)(f) == 0)
            return 0;
        if (STOCK_PTR(0x76694u, fat_errno_fn)() != -31)
            return -1;
    }
    return -1;
}

static fxp_file_t *fs_fopen(const char *full_path, const char *mode)
{
    if (!full_path || !app_pool_ready() || STOCK_PTR(0x3cc0u, sd_absent_fn)())
        return NULL;
    fs_lock();
    if (mode && (mode[0] == 'w' || mode[0] == 'a'))
        ensure_sd_dir_tree_locked(full_path);
    void *f = STOCK_PTR(0x6995cu, fat_open_fn)(full_path, mode ? mode : "rb");
    fs_unlock();
    return f;
}

static size_t fs_fread(void *ptr, size_t bytes, fxp_file_t *f)
{
    if (!ptr || !f || !bytes)
        return 0u;
    fs_lock();
    size_t n = STOCK_PTR(0x6a8f8u, fat_read_fn)(ptr, 1u, bytes, f);
    fs_unlock();
    return n;
}

static size_t fs_fwrite(const void *ptr, size_t bytes, fxp_file_t *f)
{
    if (!ptr || !f || !bytes)
        return 0u;
    fs_lock();
    size_t n = STOCK_PTR(0x6b51cu, fat_write_fn)(ptr, 1u, bytes, f);
    fs_unlock();
    return n;
}

static int fs_fclose(fxp_file_t *f)
{
    if (!f)
        return -1;
    fs_lock();
    int rc = close_file_retry_locked(f);
    fs_unlock();
    return rc;
}

static int fs_remove(const char *full_path)
{
    if (!full_path || STOCK_PTR(0x3cc0u, sd_absent_fn)())
        return -1;
    fs_lock();
    int rc = STOCK_PTR(0x6c080u, fat_remove_fn)(full_path);
    fs_unlock();
    return rc;
}

static int fs_rename(const char *old_path, const char *new_path)
{
    if (!old_path || !new_path || STOCK_PTR(0x3cc0u, sd_absent_fn)())
        return -1;
    fs_lock();
    ensure_sd_dir_tree_locked(new_path);
    int rc = STOCK_PTR(0x6bcb8u, fat_rename_fn)(old_path, new_path);
    fs_unlock();
    return rc;
}

static int fs_mkdir(const char *dir_path)
{
    if (!dir_path || STOCK_PTR(0x3cc0u, sd_absent_fn)())
        return -1;
    fs_lock();
    ensure_sd_dir_tree_locked(dir_path);
    int rc = STOCK_PTR(0x74c24u, fat_mkdir_fn)(dir_path);
    fs_unlock();
    return rc;
}

static int fs_stat(const char *full_path, struct fxp_file_stat *out)
{
    if (!full_path || !out || STOCK_PTR(0x3cc0u, sd_absent_fn)())
        return -1;
    mem_zero_fast(out, sizeof(*out));
    fs_lock();
    void *f = STOCK_PTR(0x6995cu, fat_open_fn)(full_path, "rb");
    if (f) {
        out->exists = 1u;
        size_t total = 0u, rd;
        uint8_t tmp[64];
        while ((rd = STOCK_PTR(0x6a8f8u, fat_read_fn)(tmp, 1u, sizeof(tmp), f)) > 0u)
            total += rd;
        out->size = (uint32_t)total;
        close_file_retry_locked(f);
        fs_unlock();
        return 0;
    }
    fs_unlock();
    return -1;
}

static fxp_dir_t *fs_opendir(const char *dir_path)
{
    if (!dir_path || STOCK_PTR(0x3cc0u, sd_absent_fn)())
        return NULL;
    fs_lock();
    void *d = STOCK_PTR(0x75148u, fat_opendir_fn)(dir_path);
    fs_unlock();
    return d;
}

static int fs_readdir(fxp_dir_t *d, struct fxp_dir_entry *out)
{
    if (!d || !out)
        return -1;
    fs_lock();
    for (;;) {
        const void *entry = STOCK_PTR(0x75784u, fat_readdir_fn)(d);
        if (!entry) {
            fs_unlock();
            return 0; /* EOF */
        }
        const uint8_t *const raw = *(const uint8_t *const *)entry;
        if (!raw)
            continue;
        const uint8_t attr = raw[0x0Bu];
        if (attr & 0x08u)
            continue;
        mem_zero_fast(out, sizeof(*out));
        out->is_dir = (attr & 0x10u) ? 1u : 0u;
        out->size = (uint32_t)raw[0x1Cu] |
                    ((uint32_t)raw[0x1Du] << 8) |
                    ((uint32_t)raw[0x1Eu] << 16) |
                    ((uint32_t)raw[0x1Fu] << 24);
        cstr_copy(out->name, (const char *)entry + 0x0Au, sizeof(out->name));
        fs_unlock();
        return 1;
    }
}

static int fs_closedir(fxp_dir_t *d)
{
    if (!d)
        return -1;
    fs_lock();
    int rc = STOCK_PTR(0x751f0u, fat_closedir_fn)(d);
    fs_unlock();
    return rc;
}

/* ---- Reusable NORTi Custom-Stack RTOS Wrappers ------------------------- */

int fxp_v2_task_prepare(uint32_t slot, uint32_t *out_stack_top)
{
    if (slot >= FXP_MAX_TASKS || !out_stack_top)
        return 0;
    struct fxp_v2_task_slot *s = &DS->tasks[slot];
    if (!s->active || !s->fn || !s->stack_top)
        return 0;
    STOCK_PTR(0x77740u, chg_pri_fn)(0u, (int32_t)s->prio);
    *out_stack_top = (uint32_t)s->stack_top;
    return 1;
}

int fxp_v2_task_run(void *arg)
{
    uint32_t slot = (uint32_t)(uintptr_t)arg;
    if (slot >= FXP_MAX_TASKS)
        return 0;
    struct fxp_v2_task_slot *s = &DS->tasks[slot];
    if (s->fn)
        s->fn(s->arg);
    return 0;
}

void fxp_v2_task_finish(uint32_t slot)
{
    if (slot < FXP_MAX_TASKS)
        STORE(&DS->tasks[slot].running, 0u);
}

static int rtos_task_create(void (*entry)(void *arg), void *arg,
                            void *stack_mem, size_t stack_bytes,
                            int prio, const char *name)
{
    if (!entry || !stack_mem || stack_bytes < 512u || !app_pool_ready())
        return -1;
    if (prio < FXP_PRIO_AUDIO) prio = FXP_PRIO_AUDIO;
    if (prio > FXP_PRIO_BG)    prio = FXP_PRIO_BG;

    int found = -1;
    for (int i = 0; i < (int)FXP_MAX_TASKS; ++i) {
        if (!LOAD(&DS->tasks[i].active) && !LOAD(&DS->tasks[i].running)) {
            found = i;
            break;
        }
    }
    if (found < 0)
        return -1;

    struct fxp_v2_task_slot *s = &DS->tasks[found];
    if (s->tid <= 0) {
        const struct fxp_task_params tp = {
            0u, 0u, fxp_v2_task_entry, (uint32_t)FXP_PRIO_BG,
            FXP_TASK_BOOT_STACK, EXT->task_boot_stacks[found],
            name ? name : "fxp-t"
        };
        int tid = STOCK_PTR(0x78fb0u, int (*)(uint32_t, const struct fxp_task_params *))(0u, &tp);
        if (tid <= 0)
            return -1;
        s->tid = tid;
    }

    uintptr_t top = ((uintptr_t)stack_mem + stack_bytes) & ~(uintptr_t)7u;
    s->prio = (uint8_t)prio;
    s->fn = entry;
    s->arg = arg;
    s->stack_top = top;
    STORE(&s->active, 1u);
    STORE(&s->running, 1u);

    if (STOCK_PTR(0x7a830u, int (*)(int, uint32_t))(s->tid, (uint32_t)found) != 0) {
        STORE(&s->running, 0u);
        STORE(&s->active, 0u);
        return -1;
    }
    return found;
}

static int rtos_task_join(int handle, uint32_t timeout_ms)
{
    if (handle < 0 || handle >= (int)FXP_MAX_TASKS)
        return -1;
    struct fxp_v2_task_slot *s = &DS->tasks[handle];
    uint32_t deadline = time_now_ms() + timeout_ms;
    while (LOAD(&s->running)) {
        if (timeout_ms != FXP_WAIT_FOREVER && (int32_t)(time_now_ms() - deadline) >= 0)
            return -1;
        STOCK_PTR(0x797c8u, int (*)(int))(1);
    }
    STORE(&s->active, 0u);
    return 0;
}

/* Stock RZ/A1H NORTi kernel tick (OSTM0 OCR = 319999 @ 32 MHz) is 10 ms/tick. */
static int32_t ms_to_norti_ticks(uint32_t ms)
{
    if (ms == FXP_WAIT_FOREVER)
        return -1;
    if (ms == 0u)
        return 0;
    uint32_t ticks = (ms + 9u) / 10u;
    return (int32_t)(ticks ? ticks : 1u);
}

static void rtos_delay_ms(uint32_t ms)
{
    STOCK_PTR(0x797c8u, int (*)(int))(ms ? (int)ms_to_norti_ticks(ms) : 1);
}

static void rtos_yield(void)
{
    STOCK_PTR(0x797c8u, int (*)(int))(1);
}

static int rtos_flg_create(void)
{
    for (unsigned i = 0u; i < FXP_MAX_FLGS; ++i) {
        if (!DS->flgs[i].in_use) {
            if (DS->flgs[i].flgid <= 0) {
                const struct fxp_cflg_params p = { 0u, 0u, NULL };
                int fid = STOCK_PTR(0x77eb8u, cre_flg_fn)(0u, &p);
                if (fid <= 0)
                    return -1;
                DS->flgs[i].flgid = fid;
            }
            STOCK_PTR(0x77a50u, clr_flg_fn)((uint32_t)DS->flgs[i].flgid, 0u);
            DS->flgs[i].in_use = 1u;
            return DS->flgs[i].flgid;
        }
    }
    return -1;
}

static void rtos_flg_delete(int flgid)
{
    for (unsigned i = 0u; i < FXP_MAX_FLGS; ++i) {
        if (DS->flgs[i].in_use && DS->flgs[i].flgid == flgid) {
            STOCK_PTR(0x77a50u, clr_flg_fn)((uint32_t)flgid, 0u);
            DS->flgs[i].in_use = 0u;
            return;
        }
    }
}

static int rtos_flg_set(int flgid, uint32_t bits)
{
    return (flgid > 0) ? STOCK_PTR(0x7a1e0u, set_flg_fn)((uint32_t)flgid, bits) : -1;
}

static int rtos_flg_clear(int flgid, uint32_t mask)
{
    return (flgid > 0) ? STOCK_PTR(0x77a50u, clr_flg_fn)((uint32_t)flgid, mask) : -1;
}

static int rtos_flg_wait(int flgid, uint32_t pattern, uint32_t mode,
                         uint32_t *out_ptn, uint32_t timeout_ms)
{
    if (flgid <= 0)
        return -1;
    uint32_t ptn = 0u;
    uint32_t wfmode = ((mode & FXP_FLG_WAIT_AND) ? 2u : 0u) | ((mode & FXP_FLG_WAIT_CLR) ? 4u : 0u);
    int32_t tmout = ms_to_norti_ticks(timeout_ms);
    int rc = STOCK_PTR(0x7bc64u, twai_flg_fn)((uint32_t)flgid, pattern, wfmode, &ptn, tmout);
    if (out_ptn)
        *out_ptn = ptn;
    return rc;
}

static int rtos_sem_create(int init_cnt, int max_cnt)
{
    const struct fxp_csem_params p = { 0u, init_cnt, max_cnt > 0 ? max_cnt : 1, "fxp-sem" };
    return STOCK_PTR(0x78de8u, cre_sem_fn)(0u, &p);
}

static void rtos_sem_delete(int semid)
{
    if (semid > 0)
        STOCK_PTR(0x79558u, int (*)(uint32_t))((uint32_t)semid);
}

static int rtos_sem_wait(int semid, uint32_t timeout_ms)
{
    if (semid <= 0)
        return -1;
    int32_t tmout = ms_to_norti_ticks(timeout_ms);
    return STOCK_PTR(0x7be8cu, twai_sem_fn)((uint32_t)semid, tmout);
}

static int rtos_sem_signal(int semid)
{
    return (semid > 0) ? STOCK_PTR(0x7a4c8u, sig_sem_fn)((uint32_t)semid) : -1;
}

/* ---- Input & Display Double-Buffering ---------------------------------- */

static int input_poll(struct fxp_input_event *out)
{
    if (!out)
        return 0;
    uint32_t cpsr;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    uint32_t rd = DS->in_rd;
    if (rd == DS->in_wr) {
        __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
        return 0;
    }
    *out = DS->in_q[rd % FXP_IN_QUEUE_CAP];
    DS->in_rd = rd + 1u;
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
    return 1;
}

static void input_set_key_passthrough(uint16_t key_code, int pass_through)
{
    if (key_code < FXP_KEY_GM)
        return;
    uint32_t bit = (uint32_t)(key_code - FXP_KEY_GM);
    if (bit >= 32u)
        return;
    if (pass_through) DS->key_passthrough_mask |= (1u << bit);
    else              DS->key_passthrough_mask &= ~(1u << bit);
}

static void input_forward_key(uint16_t key_code, uint8_t action)
{
    uint8_t pkt[5];
    pkt[0] = 0xE0u;
    pkt[1] = action;
    pkt[2] = (uint8_t)((key_code >> 8) & 0xFFu);
    pkt[3] = (uint8_t)(key_code & 0xFFu);
    pkt[4] = 0u;
    STOCK_PTR(0x14a1cu, proto_send_fn)(pkt, sizeof(pkt));
}

static void input_set_dial_passthrough(uint8_t dial_id, int pass_through)
{
    if (dial_id >= FXP_DIAL_COUNT)
        return;
    if (pass_through) DS->dial_passthrough_mask |= (uint8_t)(1u << dial_id);
    else              DS->dial_passthrough_mask &= (uint8_t)~(1u << dial_id);
}

static void input_beep(uint8_t tone)
{
    send_fxp_link_pkt(FXP_OP_BEEP, tone ? tone : 1u, 0u, 0u);
}

static void vdc5_latch_fb(uint32_t layer_id, uint32_t fb)
{
    if (STOCK_PTR(0x44cd0u, int (*)(void))() == 1) {
        struct vdc5_read_chg chg = { fb, NULL, NULL, NULL };
        STOCK_PTR(0x16c98u, vdc_latch_fn)(0u, layer_id, &chg);
    }
}

static int gfx_acquire_back(struct fxp_fb_buf *out, int wait_vsync)
{
    if (!out)
        return -1;
    while (DS->l5_latched_fb != 0u &&
           (REG32(0xFCFF7700u) & 0x11u) != 0u &&
           (uint32_t)(time_now_ms() - DS->l5_last_flip_ms) < 25u) {
        if (!wait_vsync)
            return -1;
        STOCK_PTR(0x797c8u, int (*)(int))(1);
    }
    const uint8_t idx = DS->l5_back_idx ? 1u : 0u;
    out->surf.pixels = (uint16_t *)(idx ? L5_FB_B_ADDR : L5_FB_A_ADDR);
    out->surf.width = FXP_SCREEN_W;
    out->surf.height = FXP_SCREEN_H;
    out->surf.stride_px = FXP_SCREEN_W;
    out->surf.format = FXP_FMT_RGB565;
    out->surf.flags = 0u;
    out->buffer_id = idx;
    out->reserved[0] = out->reserved[1] = out->reserved[2] = 0u;
    return 0;
}

static void gfx_present(void)
{
    const uint32_t idx = DS->l5_back_idx ? 4u : 3u;
    const uint32_t fb = (idx == 4u) ? L5_FB_B_ADDR : L5_FB_A_ADDR;
    __asm__ volatile("dsb" ::: "memory");
    vdc5_latch_fb(5u, fb);
    REG32(0x607C4BB0u) = (idx == 4u) ? 3u : 4u;
    DS->l5_latched_fb = fb;
    DS->l5_last_flip_ms = time_now_ms();
    DS->l5_back_idx ^= 1u;
}

/* ---- 4 KiB L2 MMU Manager + Elastic Plugin Code Slot ------------------- */

static void mmu_sync_tlb(void)
{
    __asm__ volatile(
        "dsb\n\t"
        "mcr p15, 0, %0, c8, c7, 0\n\t"
        "mcr p15, 0, %0, c7, c5, 6\n\t"
        "dsb\n\t"
        "isb\n\t"
        :: "r"(0u) : "memory");
}

static uint32_t align_code_slot(uint32_t req_bytes)
{
    uint32_t slot = (req_bytes + 4095u) & ~4095u;
    if (slot < FXP_PLUGIN_MIN_SLOT) slot = FXP_PLUGIN_MIN_SLOT;
    if (slot > FXP_PLUGIN_MAX_IMAGE) slot = FXP_PLUGIN_MAX_IMAGE;
    return slot;
}

static void populate_l2_tables(uint32_t code_slot_bytes)
{
    uint32_t code_pages = code_slot_bytes >> 12;
    for (uint32_t p = 0u; p <= 187u; ++p)
        L2_PT[0][p] = 0x60000000u + (p << 12) + FXP_L2_WC_DATA;
    for (uint32_t p = 188u; p < 256u; ++p)
        L2_PT[0][p] = 0x60000000u + (p << 12) + FXP_L2_WB_DATA;

    for (uint32_t p = 0u; p < code_pages && p < 256u; ++p)
        L2_PT[1][p] = 0x60100000u + (p << 12) + FXP_L2_WB_EXEC;
    for (uint32_t p = code_pages; p < 256u; ++p)
        L2_PT[1][p] = 0x60100000u + (p << 12) + FXP_L2_WB_DATA;

    for (uint32_t p = 0u; p <= 22u; ++p)
        L2_PT[2][p] = 0x60200000u + (p << 12) + FXP_L2_WB_DATA;
    for (uint32_t p = 23u; p <= 50u; ++p)
        L2_PT[2][p] = 0x60200000u + (p << 12) + FXP_L2_SO_DATA;
    for (uint32_t p = 51u; p <= 237u; ++p)
        L2_PT[2][p] = 0x60200000u + (p << 12) + FXP_L2_WC_DATA;
    for (uint32_t p = 238u; p < 256u; ++p)
        L2_PT[2][p] = 0x60200000u + (p << 12) + FXP_L2_SO_DATA;
}

static void fxp_mmu_enter(uint32_t code_slot_bytes)
{
    uint32_t cpsr;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    DS->code_slot_bytes = code_slot_bytes;
    populate_l2_tables(code_slot_bytes);
    STOCK_PTR(0x2f50u, cache_op_fn)(NULL, 0u);
    STOCK_PTR(0x2efcu, cache_op_fn)(NULL, 0u);
    STOCK_PTR(0x2fa8u, cache_op_fn)(L2_PT, 3072u);

    REG32(FXP_MMU_L1_600_ADDR + 0u) = ((uint32_t)&L2_PT[0][0] & 0xFFFFFC00u) | 0x01u;
    REG32(FXP_MMU_L1_600_ADDR + 4u) = ((uint32_t)&L2_PT[1][0] & 0xFFFFFC00u) | 0x01u;
    REG32(FXP_MMU_L1_600_ADDR + 8u) = ((uint32_t)&L2_PT[2][0] & 0xFFFFFC00u) | 0x01u;
    STOCK_PTR(0x2fa8u, cache_op_fn)((const void *)FXP_MMU_L1_600_ADDR, 32u);
    mmu_sync_tlb();
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
}

static void fxp_mmu_set_code_slot(uint32_t code_bytes)
{
    uint32_t slot = align_code_slot(code_bytes);
    if (slot == DS->code_slot_bytes)
        return;
    uint32_t cpsr;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    STOCK_PTR(0x2f50u, cache_op_fn)(NULL, 0u);
    uint32_t code_pages = slot >> 12;
    for (uint32_t p = 0u; p < 96u; ++p)
        L2_PT[1][p] = 0x60100000u + (p << 12) + ((p < code_pages) ? FXP_L2_WB_EXEC : FXP_L2_WB_DATA);
    DS->code_slot_bytes = slot;
    STOCK_PTR(0x2fa8u, cache_op_fn)(&L2_PT[1][0], 1024u);
    STOCK_PTR(0x2efcu, cache_op_fn)(NULL, 0u);
    mmu_sync_tlb();
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
}

static void fxp_mmu_exit(void)
{
    uint32_t cpsr;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    STOCK_PTR(0x2f50u, cache_op_fn)(NULL, 0u);
    STOCK_PTR(0x2efcu, cache_op_fn)(NULL, 0u);
    REG32(FXP_MMU_L1_600_ADDR + 0u) = FXP_MMU_L1_600_STOCK;
    REG32(FXP_MMU_L1_600_ADDR + 4u) = FXP_MMU_L1_601_STOCK;
    REG32(FXP_MMU_L1_600_ADDR + 8u) = FXP_MMU_L1_602_STOCK;
    STOCK_PTR(0x2fa8u, cache_op_fn)((const void *)FXP_MMU_L1_600_ADDR, 32u);
    mmu_sync_tlb();
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
}

/* ---- Platform Pump & Exit Check ---------------------------------------- */

static int stock_shutdown_requested(void)
{
    return REG8(STOCK_UI_LOOP_STATE + STOCK_SHUTDOWN_PENDING) != 0u ||
           REG8(STOCK_UI_LOOP_STATE + STOCK_SHUTDOWN_COMMAND) == 0x10u;
}

static void v2_pump_common(void)
{
    STOCK_PTR(0x41ff8u, void_fn)();
    fxp_tx_service();
    fxp_link_pump();

    const uint8_t swr = (((const volatile uint8_t *)STOCK_UI_ADDR)[0x6Cu] == 0xEDu);
    DS->swr_open = swr;
    if (!swr || (DS->swr_closing && (int32_t)(time_now_ms() - DS->swr_closing_until_ms) >= 0))
        DS->swr_closing = 0u;
    if (DS->swr_owned && swr)
        fxp_sq9pd_swr_service();

    STOCK_PTR(0x24cd8u, void_fn)();
    STOCK_PTR(0x24c40u, void_fn)();
    STOCK_PTR(0x2374cu, void_fn)();
    STOCK_PTR(0x24b4cu, void_fn)();
    if (DS->r6_ctx && DS->r6_ctx[0x27] == 4u)
        STOCK_PTR(0x10224u, void (*)(int))(1);

    uint32_t now = time_now_ms();
    if ((int32_t)(now - DS->last_hb_ms) >= 400) {
        DS->last_hb_ms = now;
        send_fxp_link_pkt(FXP_OP_MODE_CTRL, 2u, 0u, 0u);
    }
    if ((int32_t)(now - DS->last_rtc_ms) >= 50) {
        DS->last_rtc_ms = now;
        sync_rtc_anchor_single_writer();
    }
    fxp_link_pump();
}

static int v2_exit_requested(void)
{
    const uint8_t swr = (((const volatile uint8_t *)STOCK_UI_ADDR)[0x6Cu] == 0xEDu);
    const uint8_t swr_foreign = swr && !DS->swr_owned && !DS->swr_closing;
    return !LOAD(&DS->active_requested) || swr_foreign || stock_shutdown_requested();
}

/* ---- Minimal Launcher & V2.0 Context Builder --------------------------- */

static int vfp_bind_gfx_dsp(void *arg)
{
    struct fxp_v2_ctx *c = (struct fxp_v2_ctx *)arg;
    fxp_gfx_bind_table(&c->gfx);
    fxp_dsp_bind_table(&c->dsp);
    return 0;
}

static void build_v2_ctx(void)
{
    struct fxp_v2_ctx *c = &EXT->ctx;
    mem_zero_fast(&EXT->ctx, sizeof(EXT->ctx));
    c->abi_version = FXP_ABI_VERSION;
    c->struct_size = sizeof(EXT->ctx);

    size_t n = 0u;
    uintptr_t vbase = (uintptr_t)FXP_PLUGIN_LOAD_BASE + DS->code_slot_bytes;
    if ((uintptr_t)FXP_INPLACE_AD_BASE > vbase) {
        EXT->spans[n].base  = (void *)vbase;
        EXT->spans[n].bytes = (size_t)((uintptr_t)FXP_INPLACE_AD_BASE - vbase);
        EXT->spans[n].flags = FXP_MEM_MAIN_VRAM;
        ++n;
    }
    EXT->spans[n].base  = (void *)FXP_EXTRA_VRAM_BASE;
    EXT->spans[n].bytes = (size_t)(FXP_EXTRA_VRAM_END - FXP_EXTRA_VRAM_BASE);
    EXT->spans[n].flags = FXP_MEM_EXTRA_VRAM;
    ++n;
    if (DS->fast_sram_base && DS->fast_sram_bytes) {
        EXT->spans[n].base  = DS->fast_sram_base;
        EXT->spans[n].bytes = DS->fast_sram_bytes;
        EXT->spans[n].flags = FXP_MEM_FAST_SRAM;
        ++n;
    }
    EXT->span_count = n;
    c->mem = EXT->spans;
    c->mem_count = n;

    c->pump           = v2_pump_common;
    c->exit_requested = v2_exit_requested;

    c->gfx.acquire_back = gfx_acquire_back;
    c->gfx.present      = gfx_present;
    fxp_vfp_call(vfp_bind_gfx_dsp, c);

    c->rtos.task_create = rtos_task_create;
    c->rtos.task_join   = rtos_task_join;
    c->rtos.delay_ms    = rtos_delay_ms;
    c->rtos.yield       = rtos_yield;
    c->rtos.flg_create  = rtos_flg_create;
    c->rtos.flg_delete  = rtos_flg_delete;
    c->rtos.flg_set     = rtos_flg_set;
    c->rtos.flg_clear   = rtos_flg_clear;
    c->rtos.flg_wait    = rtos_flg_wait;
    c->rtos.sem_create  = rtos_sem_create;
    c->rtos.sem_delete  = rtos_sem_delete;
    c->rtos.sem_wait    = rtos_sem_wait;
    c->rtos.sem_signal  = rtos_sem_signal;

    c->time.now_ms        = time_now_ms;
    c->time.now_us        = time_now_us;
    c->time.get_utc_sync  = time_get_utc_sync;
    c->time.adjust_utc_ms = time_adjust_utc_ms;

    c->input.poll                 = input_poll;
    c->input.set_key_passthrough  = input_set_key_passthrough;
    c->input.forward_key          = input_forward_key;
    c->input.set_dial_passthrough = input_set_dial_passthrough;
    c->input.beep                 = input_beep;

    c->audio.set_sample_rate = audio_set_sample_rate;
    c->audio.rx_enable       = audio_rx_enable;
    c->audio.rx_read         = audio_rx_read;
    c->audio.tx_available    = audio_tx_available;
    c->audio.tx_start        = audio_tx_start;
    c->audio.tx_space        = audio_tx_space;
    c->audio.tx_write        = audio_tx_write;
    c->audio.tx_end          = audio_tx_end;
    c->audio.tx_abort        = audio_tx_abort;
    c->audio.tx_state        = audio_tx_state;
    c->audio.get_stream_info = audio_get_stream_info;

    c->radio.get_state      = radio_get_state;
    c->radio.get_tx_meter   = radio_get_tx_meter;
    c->radio.cat_cmd        = radio_cat_cmd;
    c->radio.cw_abort       = radio_cw_abort;
    c->radio.swr_start      = radio_swr_start;
    c->radio.swr_stop       = radio_swr_stop;
    c->radio.swr_close      = radio_swr_close;
    c->radio.swr_poll       = radio_swr_poll;

    c->fs.fopen    = fs_fopen;
    c->fs.fread    = fs_fread;
    c->fs.fwrite   = fs_fwrite;
    c->fs.fclose   = fs_fclose;
    c->fs.remove   = fs_remove;
    c->fs.rename   = fs_rename;
    c->fs.mkdir    = fs_mkdir;
    c->fs.stat     = fs_stat;
    c->fs.opendir  = fs_opendir;
    c->fs.readdir  = fs_readdir;
    c->fs.closedir = fs_closedir;

    c->scope.rx_enable = scope_rx_enable;
    c->scope.rx_read   = scope_rx_read;
    c->scope.get_info  = scope_get_info;
}

static void launcher_scan_plugins(void)
{
    DS->app_count = 0u;
    DS->launcher_sel = 0u;
    DS->launcher_err[0] = '\0';
    mem_zero_fast(EXT->apps, sizeof(EXT->apps));

    char cand_names[FXP_MAX_APPS][48];
    uint32_t cand_sizes[FXP_MAX_APPS];
    unsigned cand_cnt = 0u;

    fxp_dir_t *d = fs_opendir("I:\\FTX-1\\PLUGINS");
    if (!d)
        return;
    struct fxp_dir_entry ent;
    while (cand_cnt < FXP_MAX_APPS && fs_readdir(d, &ent) > 0) {
        if (ent.is_dir || !ends_with_fxp_ci(ent.name))
            continue;
        cstr_copy(cand_names[cand_cnt], ent.name, sizeof(cand_names[0]));
        cand_sizes[cand_cnt] = ent.size;
        cand_cnt++;
    }
    fs_closedir(d);

    for (unsigned i = 0u; i < cand_cnt && DS->app_count < FXP_MAX_APPS; ++i) {
        char full[80];
        cstr_copy(full, "I:\\FTX-1\\PLUGINS\\", sizeof(full));
        size_t pos = cstr_len(full);
        cstr_copy(full + pos, cand_names[i], sizeof(full) - pos);

        fxp_file_t *f = fs_fopen(full, "rb");
        if (!f)
            continue;
        struct fxp_manifest m;
        size_t rd = fs_fread(&m, sizeof(m), f);
        fs_fclose(f);
        if (rd != sizeof(m) || m.magic != FXP_MAGIC ||
            m.format_version != FXP_FORMAT_VERSION || m.target_abi != FXP_ABI_VERSION)
            continue;
        if (crc32_le(&m, sizeof(m) - 4u) != m.header_crc32)
            continue;
        if (m.code_offset < sizeof(m) || !m.code_size ||
            m.code_size + m.bss_size > FXP_PLUGIN_MAX_IMAGE)
            continue;

        struct fxp_app_entry *slot = &EXT->apps[DS->app_count++];
        slot->manifest = m;
        cstr_copy(slot->path, full, sizeof(slot->path));
        slot->file_bytes = cand_sizes[i] ? cand_sizes[i] : (m.code_offset + m.code_size);
        slot->valid = 1u;
    }
    DS->launcher_dirty = 1u;
}

static int launcher_draw_vfp(void *arg)
{
    (void)arg;
    struct fxp_fb_buf fb;
    if (gfx_acquire_back(&fb, 1) != 0)
        return -1;
    struct fxp_surface *s = &fb.surf;
    fxp_gfx_fill_rect(s, 0, 0, FXP_SCREEN_W, FXP_SCREEN_H, FXP_COL_BG);

    /* TopBar */
    struct fxp_radio_state r;
    struct fxp_time_sync ts;
    struct fxp_datetime dt;
    radio_get_state(&r);
    time_get_utc_sync(&ts);
    fxp_utc_us_to_datetime(&ts, &dt);

    fxp_gfx_fill_rect(s, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H, FXP_COL_TOPBAR);
    fxp_gfx_hline(s, 0, FXP_TOPBAR_H - 1, FXP_SCREEN_W, FXP_COL_BORDER);
    fxp_gfx_fill_rect(s, 8, 6, 40, 24, r.is_tx ? FXP_COL_RED : FXP_COL_GREEN);
    fxp_gfx_text(s, 18, 11, r.is_tx ? "TX" : "RX", 14u, FXP_COL_BLACK, FXP_COL_GREEN, FXP_GFX_TRANSPARENT);
    char fbuf[16];
    uint32_t mhz = (uint32_t)((r.vfo_a_hz / 1000000ull));
    uint32_t khz = (uint32_t)((r.vfo_a_hz / 1000ull) % 1000ull);
    uint32_t hz  = (uint32_t)(r.vfo_a_hz % 1000ull);
    int n = fmt_u32(fbuf, sizeof(fbuf), mhz);
    fbuf[n++] = '.';
    fbuf[n++] = (char)('0' + (khz / 100u) % 10u);
    fbuf[n++] = (char)('0' + (khz / 10u) % 10u);
    fbuf[n++] = (char)('0' + khz % 10u);
    fbuf[n++] = '.';
    fbuf[n++] = (char)('0' + (hz / 100u) % 10u);
    fbuf[n++] = (char)('0' + (hz / 10u) % 10u);
    fbuf[n++] = (char)('0' + hz % 10u);
    fbuf[n] = '\0';
    fxp_gfx_text(s, 56, 6, fbuf, 24u, FXP_COL_TEXT, FXP_COL_TOPBAR, FXP_GFX_TRANSPARENT);
    fxp_gfx_text(s, 450, 11, "FXP V2.1-DEV LAUNCHER", 14u, FXP_COL_FOCUS, FXP_COL_TOPBAR, FXP_GFX_TRANSPARENT);

    char clk[10];
    clk[0] = (char)('0' + (dt.hour / 10u) % 10u);
    clk[1] = (char)('0' + dt.hour % 10u);
    clk[2] = ':';
    clk[3] = (char)('0' + (dt.min / 10u) % 10u);
    clk[4] = (char)('0' + dt.min % 10u);
    clk[5] = ':';
    clk[6] = (char)('0' + (dt.sec / 10u) % 10u);
    clk[7] = (char)('0' + dt.sec % 10u);
    clk[8] = 'Z';
    clk[9] = '\0';
    fxp_gfx_text(s, 712, 11, clk, 14u, FXP_COL_TEXT, FXP_COL_TOPBAR, FXP_GFX_TRANSPARENT);

    if (DS->launcher_err[0]) {
        fxp_gfx_fill_rect(s, 14, FXP_TOPBAR_H + 6, FXP_SCREEN_W - 28, 22, FXP_RGB565(96, 16, 16));
        fxp_gfx_text(s, 22, FXP_TOPBAR_H + 10, DS->launcher_err, 14u, FXP_COL_TEXT, 0u, FXP_GFX_TRANSPARENT);
    }

    if (DS->app_count == 0u) {
        fxp_gfx_text(s, 210, 210, "NO V2 .FXP PLUGINS IN I:\\FTX-1\\PLUGINS", 14u,
                     FXP_COL_MUTED, FXP_COL_BG, FXP_GFX_TRANSPARENT);
    } else {
        for (unsigned slot_i = 0u; slot_i < DS->app_count && slot_i < 6u; ++slot_i) {
            const struct fxp_app_entry *app = &EXT->apps[slot_i];
            int col = (int)(slot_i % 3u);
            int row = (int)(slot_i / 3u);
            int cw = 248, ch = 172;
            int cx = 16 + col * (cw + 12);
            int cy = FXP_BODY_Y + 26 + row * (ch + 12);
            int sel = (slot_i == DS->launcher_sel);
            uint16_t ctop = sel ? FXP_RGB565(32, 52, 78) : FXP_COL_PANEL;
            uint16_t cbot = sel ? FXP_RGB565(18, 30, 48) : FXP_COL_BG;
            fxp_gfx_round_card(s, cx, cy, cw, ch, 8, ctop, cbot, sel ? FXP_COL_FOCUS : FXP_COL_BORDER, sel);
            fxp_gfx_blit_icon4bpp(s, cx + 12, cy + 12, 2, app->manifest.icon_palette, app->manifest.icon_24x24_4bpp);
            fxp_gfx_text(s, cx + 70, cy + 14, app->manifest.title, 14u, FXP_COL_TEXT, ctop, FXP_GFX_TRANSPARENT);
            fxp_gfx_text(s, cx + 70, cy + 32, app->manifest.version, 14u, FXP_COL_ACCENT, ctop, FXP_GFX_TRANSPARENT);
            char sum[28];
            cstr_copy(sum, app->manifest.summary, sizeof(sum));
            fxp_gfx_text(s, cx + 12, cy + 76, sum, 14u, FXP_COL_MUTED, ctop, FXP_GFX_TRANSPARENT);
        }
    }

    /* SoftBar */
    fxp_gfx_fill_rect(s, 0, FXP_SOFTBAR_Y, FXP_SCREEN_W, FXP_SOFTBAR_H, FXP_COL_TOPBAR);
    fxp_gfx_hline(s, 0, FXP_SOFTBAR_Y, FXP_SCREEN_W, FXP_COL_BORDER);
    static const char *const sk[5] = { "EXIT", "LAUNCH", "SCAN", "", "" };
    for (int sl = 0; sl < 5; ++sl) {
        if (!sk[sl][0]) continue;
        int bx = sl * (FXP_SCREEN_W / 6) + 3;
        int bw = (FXP_SCREEN_W / 6) - 6;
        uint16_t bg = (sl == 1 && DS->app_count > 0u) ? FXP_RGB565(12, 68, 116) : FXP_COL_PANEL_ALT;
        uint16_t bd = (sl == 1 && DS->app_count > 0u) ? FXP_COL_ACCENT : FXP_COL_BORDER;
        fxp_gfx_round_card(s, bx, FXP_SOFTBAR_Y + 5, bw, FXP_SOFTBAR_H - 10, 4, bg, bg, bd, 0);
        int tw = (int)cstr_len(sk[sl]) * 8;
        fxp_gfx_text(s, bx + (bw - tw) / 2, FXP_SOFTBAR_Y + 17, sk[sl], 14u, FXP_COL_TEXT, bg, FXP_GFX_TRANSPARENT);
    }

    gfx_present();
    return 0;
}

struct vfp_plugin_call_arg {
    fxp_v2_main_fn fn;
    const struct fxp_v2_ctx *ctx;
    int rc;
};

static int vfp_tramp_plugin_main(void *p)
{
    struct vfp_plugin_call_arg *a = (struct vfp_plugin_call_arg *)p;
    a->rc = a->fn(a->ctx);
    return 0;
}

static void launcher_launch_slot(unsigned slot_idx)
{
    if (slot_idx >= DS->app_count || !EXT->apps[slot_idx].valid)
        return;
    const struct fxp_app_entry *slot = &EXT->apps[slot_idx];
    const uint32_t code_sz = slot->manifest.code_size;
    const uint32_t bss_sz  = slot->manifest.bss_size;
    if (!code_sz || code_sz + bss_sz > FXP_PLUGIN_MAX_IMAGE) {
        cstr_copy(DS->launcher_err, "IMAGE TOO LARGE", sizeof(DS->launcher_err));
        DS->launcher_dirty = 1u;
        return;
    }

    /* Map 0x60100000..code+bss writable data during load, then verify CRC & flip to WB_EXEC. */
    fxp_mmu_set_code_slot(code_sz + bss_sz);
    fxp_file_t *f = fs_fopen(slot->path, "rb");
    if (!f) {
        cstr_copy(DS->launcher_err, "OPEN FAILED", sizeof(DS->launcher_err));
        DS->launcher_dirty = 1u;
        return;
    }
    uint8_t skip[64];
    uint32_t rem = slot->manifest.code_offset;
    while (rem > 0u) {
        uint32_t chunk = rem > sizeof(skip) ? sizeof(skip) : rem;
        if (fs_fread(skip, chunk, f) != chunk) {
            fs_fclose(f);
            cstr_copy(DS->launcher_err, "SEEK FAILED", sizeof(DS->launcher_err));
            DS->launcher_dirty = 1u;
            return;
        }
        rem -= chunk;
    }
    uint8_t *const dst = (uint8_t *)FXP_PLUGIN_LOAD_BASE;
    if (fs_fread(dst, code_sz, f) != code_sz) {
        fs_fclose(f);
        cstr_copy(DS->launcher_err, "READ FAILED", sizeof(DS->launcher_err));
        DS->launcher_dirty = 1u;
        return;
    }
    fs_fclose(f);

    if (crc32_le(dst, code_sz) != slot->manifest.payload_crc32) {
        cstr_copy(DS->launcher_err, "PAYLOAD CRC ERROR", sizeof(DS->launcher_err));
        DS->launcher_dirty = 1u;
        return;
    }
    if (bss_sz)
        mem_zero_fast(dst + code_sz, bss_sz);

    const uint32_t sync_bytes = (code_sz + bss_sz + 31u) & ~31u;
    STOCK_PTR(0x2fa8u, cache_op_fn)(dst, sync_bytes);
    __asm__ volatile("dsb" ::: "memory");
    STOCK_PTR(0x2efcu, cache_op_fn)(dst, sync_bytes);
    __asm__ volatile("isb" ::: "memory");

    const struct fxp_plugin_entry *entry =
        (const struct fxp_plugin_entry *)(dst + slot->manifest.entry_offset);
    if (entry->abi_version != FXP_ABI_VERSION ||
        entry->struct_size < sizeof(*entry) || !entry->on_main) {
        cstr_copy(DS->launcher_err, "BAD V2 ENTRY", sizeof(DS->launcher_err));
        DS->launcher_dirty = 1u;
        return;
    }

    /* Clear stale input & audio ring state before handing control to plugin;
     * swallow any trailing release of the launcher's OPEN touch so it never
     * leaks into the plugin's softbar (e.g. FT8 TX NEXT). */
    DS->touch_suppress_until_up = DS->touch_down;
    DS->in_rd = DS->in_wr = 0u;
    DS->rx_rd = DS->rx_wr = 0u;
    DS->rx_enabled = 0u;
    DS->rx_notify_flgid = 0;
    DS->tx_notify_flgid = 0;
    DS->scope_rd = DS->scope_wr = 0u;
    DS->scope_enabled = 0u;
    DS->scope_notify_flgid = 0;
    DS->key_passthrough_mask = 0u;
    DS->dial_passthrough_mask = 0u;
    DS->sample_rate_hz = 16000u;
    DS->launcher_err[0] = '\0';

    STORE(&DS->cat_wait_active, 0u);
    STORE(&DS->cat_resp_done, 0u);
    build_v2_ctx();
    DS->plugin_running = 1u;
    struct vfp_plugin_call_arg call = { entry->on_main, &EXT->ctx, 0 };
    fxp_vfp_call(vfp_tramp_plugin_main, &call);
    DS->plugin_running = 0u;

    /* Clean safety guard upon plugin return (trusted teardown fallback) */
    STORE(&DS->cat_wait_active, 0u);
    STORE(&DS->cat_resp_done, 0u);
    STORE(&DS->rx_enabled, 0u);
    STORE(&DS->scope_enabled, 0u);
    DS->rx_notify_flgid = 0;
    DS->tx_notify_flgid = 0;
    DS->scope_notify_flgid = 0;
    if (DS->tx_started_by_us)
        audio_tx_abort();
    if (DS->swr_owned)
        radio_swr_close();
    DS->key_passthrough_mask = 0u;
    DS->dial_passthrough_mask = 0u;
    DS->touch_suppress_until_up = DS->touch_down;
    DS->in_rd = DS->in_wr = 0u;
    fxp_mmu_set_code_slot(FXP_PLUGIN_MIN_SLOT);
    DS->launcher_dirty = 1u;
}

/* ---- Mode Enter / Exit ------------------------------------------------- */

static int fxp_host_screen_ready(void)
{
    const volatile uint8_t *sui = (const volatile uint8_t *)STOCK_UI_ADDR;
    const uint8_t t = sui[0];
    return REG8(0x6093994Du) <= 0x1Fu &&
           (t == 0u || t == 0x20u || t == 0x60u || t == 0x62u);
}

static int enter_fxp_mode(void)
{
    if (!app_pool_ready()) {
        DS->active_requested = 0u;
        send_fxp_link_pkt(FXP_OP_MODE_CTRL, 0u, 0u, 0u);
        return 0;
    }
    void *raw = STOCK_PTR(0x76f24u, void *(*)(size_t))(FXP_FAST_SRAM_BYTES + 31u);
    if (raw) {
        DS->fast_sram_raw = raw;
        DS->fast_sram_base = (void *)(((uintptr_t)raw + 31u) & ~(uintptr_t)31u);
        DS->fast_sram_bytes = FXP_FAST_SRAM_BYTES;
    } else {
        DS->fast_sram_raw = NULL;
        DS->fast_sram_base = NULL;
        DS->fast_sram_bytes = 0u;
    }

    DS->swr_owned = 0u;
    DS->swr_closing = 0u;
    STORE(&DS->cat_wait_active, 0u);
    STORE(&DS->cat_resp_done, 0u);
    DS->cat_cw_seq_mask = 0u;
    DS->exit_retries = 0u;
    DS->tx_started_by_us = 0u;
    STORE(&DS->tx_closing, 0u);
    STORE(&DS->tx_fault, 0u);
    DS->tx_lease_state = FXP_TX_STATE_IDLE;
    DS->sample_rate_hz = 16000u;
    tx_dma_reset();
    DS->in_rd = DS->in_wr = 0u;
    DS->rx_rd = DS->rx_wr = 0u;
    DS->scope_rd = DS->scope_wr = 0u;
    DS->scope_enabled = 0u;
    DS->touch_down = 0u;
    DS->touch_suppress_until_up = 0u;
    DS->rx_notify_flgid = 0;
    DS->tx_notify_flgid = 0;
    DS->scope_notify_flgid = 0;
    DS->key_passthrough_mask = 0u;
    DS->dial_passthrough_mask = 0u;

    /* Raise stock root task priority 8 -> 6 so background prio 7/8 tasks cannot starve UI/pump */
    STOCK_PTR(0x77740u, chg_pri_fn)(0u, FXP_PRIO_UI);

    fxp_mmu_enter(FXP_PLUGIN_MIN_SLOT);
    STOCK_PTR(0x17050u, vdc_ck_fn)(0u, 5u, 0u, NULL);

    DS->l5_back_idx = (REG32(0x607C4BB0u) == 4u) ? 1u : 0u;
    DS->l5_latched_fb = 0u;
    DS->l5_last_flip_ms = 0u;
    sync_rtc_anchor_single_writer();
    launcher_scan_plugins();
    fxp_vfp_call(launcher_draw_vfp, NULL);
    DS->launcher_dirty = 0u;

    STORE(&DS->vram_owned, 1u);
    DS->last_hb_ms = time_now_ms();
    return 1;
}

static void exit_fxp_mode(void)
{
    STORE(&DS->cat_wait_active, 0u);
    STORE(&DS->cat_resp_done, 0u);
    DS->cat_cw_seq_mask = 0u;
    if (DS->swr_owned)
        radio_swr_close();
    if (DS->tx_started_by_us || LOAD(&DS->tx_lease_state) != FXP_TX_STATE_IDLE)
        audio_tx_abort();
    STORE(&DS->rx_enabled, 0u);
    STORE(&DS->scope_enabled, 0u);

    /* Wait for any borrowed TX DMA3 frame in L3_FB_ADDR/AD to finish before
     * tearing down L2 MMU mappings or zeroing L3_FB_ADDR. */
    const uint32_t dma_wait_end = time_now_ms() + 120u;
    while (LOAD(&DS->tx_borrowed) != NULL) {
        fxp_tx_service();
        fxp_link_pump();
        if ((int32_t)(time_now_ms() - dma_wait_end) >= 0)
            break;
        STOCK_PTR(0x797c8u, int (*)(int))(1);
    }

    DS->key_passthrough_mask = 0u;
    DS->dial_passthrough_mask = 0u;
    DS->in_rd = DS->in_wr;
    DS->touch_down = 0u;
    DS->touch_suppress_until_up = 0u;
    STORE(&DS->tx_fault, 0u);

    STOCK_PTR(0x17050u, vdc_ck_fn)(0u, 5u, 1u, NULL);
    fxp_mmu_exit();
    STORE(&DS->vram_owned, 0u);

    if (DS->fast_sram_raw) {
        STOCK_PTR(0x76f80u, void (*)(void *))(DS->fast_sram_raw);
        DS->fast_sram_raw = NULL;
        DS->fast_sram_base = NULL;
        DS->fast_sram_bytes = 0u;
    }

    STOCK_PTR(0x77740u, chg_pri_fn)(0u, 8);

    STOCK_PTR(0xbdd15u, zero_fn)((void *)L3_FB_ADDR, FB_BYTES);
    STOCK_PTR(0xbdd15u, zero_fn)((void *)L4_FB_A_ADDR, FB_BYTES);
    STOCK_PTR(0xbdd15u, zero_fn)((void *)L4_FB_B_ADDR, FB_BYTES);

    REG32(0x607C4BACu) = 1u;
    const volatile uint8_t *sui = (const volatile uint8_t *)STOCK_UI_ADDR;
    STOCK_PTR(0x410d0u, void (*)(const volatile void *, const volatile void *, int, uint32_t))(
        sui, sui, 1, REG8(0x60939947u));
    if (sui[0] == 0x62u)
        STOCK_PTR(0x2bb54u, void (*)(const volatile void *, const volatile void *, int))(sui, sui, 1);
    STOCK_PTR(0x24914u, u32_fn)(1u);
    REG8(0x607C07B9u) = 1u;
    STOCK_PTR(0x61db4u, void_fn)();

    STOCK_PTR(0xbdd15u, zero_fn)((void *)L5_FB_A_ADDR, FB_BYTES);
    STOCK_PTR(0xbdd15u, zero_fn)((void *)L5_FB_B_ADDR, FB_BYTES);
    REG32(0x607C4BB0u) = 3u;
    vdc5_latch_fb(4u, L4_FB_A_ADDR);
    vdc5_latch_fb(5u, L5_FB_A_ADDR);
    DS->l5_latched_fb = 0u;

    uint32_t cpsr;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    EXT->link_p1_rd = EXT->link_p1_wr;
    EXT->link_p2_rd = EXT->link_p2_wr;
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");

    send_fxp_link_pkt(FXP_OP_MODE_CTRL, 0u, 0u, 0u);
    DS->exit_retries = 8u;
    DS->exit_retry_ms = time_now_ms() + 200u;
}

static void init_sram_once(void)
{
    if (LOAD(&DS->magic) == FXP_STATE_MAGIC)
        return;
    uint32_t cpsr;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    if (DS->magic == FXP_STATE_MAGIC) {
        __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
        return;
    }
    mem_zero_fast((void *)FXP_SRAM_EXT_BASE, sizeof(struct fxp_sram_ext));
    mem_zero_fast((void *)FXP_VFP_STATE_BASE, sizeof(struct fxp_vfp_state));
    for (unsigned i = 0u; i < 256u; ++i)
        VFP->tid_to_slot[i] = 0xFFu;
    STORE(&VFP->magic, FXP_VFP_MAGIC);
    mem_zero_fast((void *)FXP_SRAM_STATE_BASE, sizeof(struct fxp_display_state));
    DS->af_vol = 40u;
    DS->sql_level = 15u;
    DS->vfo_a_hz = 14074000u;
    DS->vfo_b_hz = 7074000u;
    DS->filter_hz = 2400u;
    DS->mode_b_raw = FXP_MODE_USB;
    DS->cw_wpm = 20u;
    DS->vdd_deci_volts = 120u;
    DS->mode_a_raw = 9u;
    DS->sample_rate_hz = 16000u;
    DS->prev_pmccntr = time_now_us();
    STORE(&DS->magic, FXP_STATE_MAGIC);
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
}

/* ---- Hardware Hooks (Called from fxp_display_hooks.S) ------------------ */

int fxp_ui_worker(uint8_t *r6_ctx)
{
    init_sram_once();
    DS->ui_tid = REG8(0x608bfe10u);
    DS->r6_ctx = r6_ctx;
    if (stock_shutdown_requested()) {
        if (LOAD(&DS->vram_owned))
            exit_fxp_mode();
        return 0;
    }
    STOCK_PTR(0x41ff8u, void_fn)();
    fxp_tx_service();
    fxp_link_pump();

    const uint8_t swr = (((const volatile uint8_t *)STOCK_UI_ADDR)[0x6Cu] == 0xEDu);
    DS->swr_open = swr;
    if (!swr || (DS->swr_closing && (int32_t)(time_now_ms() - DS->swr_closing_until_ms) >= 0))
        DS->swr_closing = 0u;
    const uint8_t swr_foreign = swr && !DS->swr_owned && !DS->swr_closing;

    if (!DS->vram_owned) {
        if (!swr && DS->active_requested && fxp_host_screen_ready()) {
            if (!enter_fxp_mode())
                return 0;
        } else {
            if (DS->exit_retries > 0u && (int32_t)(time_now_ms() - DS->exit_retry_ms) >= 0) {
                DS->exit_retries--;
                DS->exit_retry_ms = time_now_ms() + 200u;
                send_fxp_link_pkt(FXP_OP_MODE_CTRL, 0u, 0u, 0u);
            }
            return 0;
        }
    }

    if (swr_foreign || !DS->active_requested) {
        exit_fxp_mode();
        return 0;
    }

    v2_pump_common();

    struct fxp_input_event ev;
    int launch_req = -1;
    while (input_poll(&ev)) {
        if (ev.type == FXP_IN_KEY && ev.action == FXP_KEY_PRESS) {
            if (ev.code == FXP_KEY_BACK) {
                DS->active_requested = 0u;
            } else if (ev.code == FXP_KEY_FUNC && DS->app_count > 0u) {
                launch_req = (int)DS->launcher_sel;
            }
        } else if (ev.type == FXP_IN_DIAL && DS->app_count > 0u) {
            int nxt = ((int)DS->launcher_sel + ev.delta) % (int)DS->app_count;
            if (nxt < 0) nxt += (int)DS->app_count;
            DS->launcher_sel = (uint8_t)nxt;
            DS->launcher_dirty = 1u;
        } else if (ev.type == FXP_IN_TOUCH && ev.action == FXP_TOUCH_DOWN) {
            if (ev.y >= FXP_SOFTBAR_Y) {
                int sl = ev.x / (FXP_SCREEN_W / 6);
                if (sl == 0) DS->active_requested = 0u;
                else if (sl == 1 && DS->app_count > 0u) launch_req = (int)DS->launcher_sel;
                else if (sl == 2) launcher_scan_plugins();
            } else if (ev.y >= FXP_BODY_Y + 26) {
                for (unsigned i = 0u; i < DS->app_count && i < 6u; ++i) {
                    int col = (int)(i % 3u);
                    int row = (int)(i / 3u);
                    int cx = 16 + col * 260;
                    int cy = FXP_BODY_Y + 26 + row * 184;
                    if (ev.x >= cx && ev.x < cx + 248 && ev.y >= cy && ev.y < cy + 172) {
                        DS->launcher_sel = (uint8_t)i;
                        DS->launcher_dirty = 1u;
                        break;
                    }
                }
            }
        }
    }

    if (launch_req >= 0 && DS->active_requested) {
        launcher_launch_slot((unsigned)launch_req);
        if (!DS->active_requested || v2_exit_requested()) {
            exit_fxp_mode();
            return 0;
        }
    }

    if (DS->launcher_dirty || DS->l5_latched_fb == 0u) {
        fxp_vfp_call(launcher_draw_vfp, NULL);
        DS->launcher_dirty = 0u;
    }

    if (!DS->active_requested) {
        exit_fxp_mode();
        return 0;
    }
    return 1;
}

void fxp_pre_swap(void)
{
    if (DS && DS->magic == FXP_STATE_MAGIC && LOAD(&DS->vram_owned))
        return;
    ((void (*)(void))0x604b0badu)();
}

uint32_t fxp_panel_hit(uint32_t x, uint32_t y, uint16_t *detail)
{
    if (DS && DS->magic == FXP_STATE_MAGIC && LOAD(&DS->vram_owned)) {
        DS->last_touch_x = (uint16_t)(x >= FXP_SCREEN_W ? FXP_SCREEN_W - 1u : x);
        DS->last_touch_y = (uint16_t)(y >= FXP_SCREEN_H ? FXP_SCREEN_H - 1u : y);
        if (detail)
            *detail = 0u;
        return 0x1200u;
    }
    return STOCK_PTR(0xc61e0u, uint32_t (*)(uint32_t, uint32_t, uint16_t *))(x, y, detail);
}

int fxp_on_hw_touch(uint32_t pressed, uint32_t event, uint32_t detail)
{
    (void)event;
    (void)detail;
    if (!DS || DS->magic != FXP_STATE_MAGIC || !LOAD(&DS->vram_owned))
        return 0;
    const uint8_t act = pressed ? (DS->touch_down ? FXP_TOUCH_MOVE : FXP_TOUCH_DOWN) : FXP_TOUCH_UP;
    DS->touch_down = pressed ? 1u : 0u;
    if (DS->touch_suppress_until_up) {
        if (!pressed)
            DS->touch_suppress_until_up = 0u;
        return 1;
    }

    uint32_t cpsr;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    const uint32_t rd = DS->in_rd;
    const uint32_t wr = DS->in_wr;
    if (act == FXP_TOUCH_MOVE && wr != rd) {
        struct fxp_input_event *last = &DS->in_q[(wr - 1u) % FXP_IN_QUEUE_CAP];
        if (last->type == FXP_IN_TOUCH && last->action == FXP_TOUCH_MOVE) {
            last->x = (int16_t)DS->last_touch_x;
            last->y = (int16_t)DS->last_touch_y;
            __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
            return 1;
        }
    }
    if (wr - rd < FXP_IN_QUEUE_CAP) {
        struct fxp_input_event *slot = &DS->in_q[wr % FXP_IN_QUEUE_CAP];
        slot->type = FXP_IN_TOUCH;
        slot->action = act;
        slot->code = 0u;
        slot->x = (int16_t)DS->last_touch_x;
        slot->y = (int16_t)DS->last_touch_y;
        slot->delta = 0;
        DS->in_wr = wr + 1u;
    }
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
    return 1;
}

int fxp_on_hw_key(uint32_t code_u32, uint32_t action_u32)
{
    if (!DS || DS->magic != FXP_STATE_MAGIC || !LOAD(&DS->vram_owned))
        return 0;
    const uint16_t code = (uint16_t)(code_u32 & 0xFFFFu);
    const uint8_t action = (uint8_t)(action_u32 & 0xFFu);
    if (code == FXP_KEY_PWR_LOCK || code == FXP_KEY_SDX)
        return 0;
    if (code >= FXP_KEY_GM && (uint32_t)(code - FXP_KEY_GM) < 32u) {
        if ((DS->key_passthrough_mask >> (code - FXP_KEY_GM)) & 1u) {
            input_forward_key(code, action);
            return 1;
        }
    }
    uint32_t cpsr;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    const uint32_t wr = DS->in_wr;
    if (wr - DS->in_rd < FXP_IN_QUEUE_CAP) {
        struct fxp_input_event *slot = &DS->in_q[wr % FXP_IN_QUEUE_CAP];
        slot->type = FXP_IN_KEY;
        slot->action = action;
        slot->code = code;
        slot->x = 0;
        slot->y = 0;
        slot->delta = 0;
        DS->in_wr = wr + 1u;
    }
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
    return 1;
}

int fxp_on_hw_enc(uint8_t *pot)
{
    if (!DS || DS->magic != FXP_STATE_MAGIC || !LOAD(&DS->vram_owned) || !pot)
        return 0;
    const uint8_t dial_id = pot[0];
    const int8_t delta = (int8_t)pot[1];
    if (dial_id >= FXP_DIAL_COUNT || delta == 0)
        return 0;

    uint32_t cpsr;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    const uint32_t wr = DS->in_wr;
    if (wr - DS->in_rd < FXP_IN_QUEUE_CAP) {
        struct fxp_input_event *slot = &DS->in_q[wr % FXP_IN_QUEUE_CAP];
        slot->type = FXP_IN_DIAL;
        slot->action = 0u;
        slot->code = dial_id;
        slot->x = 0;
        slot->y = 0;
        slot->delta = delta;
        DS->in_wr = wr + 1u;
    }
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");

    if ((DS->dial_passthrough_mask >> dial_id) & 1u)
        return 0;
    if (dial_id == FXP_DIAL_VOL || dial_id == FXP_DIAL_SQL)
        return 0;
    return 1;
}

/* Plane 0 Audio Capture ISR: unconditionally monotonic rx_total_samples, zero VFP */
uint32_t fxp_audio_capture(const volatile uint16_t *frame)
{
    const uint32_t orig = STOCK_PTR(0x450b4u, stock_audio_fn)(frame);
    if (!DS || DS->magic != FXP_STATE_MAGIC)
        return orig;

    STOCK_PTR(0x03000u, cache_op_fn)((const void *)frame, (FXP_RX_MAX_SAMPLES + 2u) * sizeof(uint16_t));
    uint32_t count = frame[0];
    if (!count || count > FXP_RX_MAX_SAMPLES)
        return orig;

    const uint32_t first_sample = DS->rx_total_samples;
    DS->rx_total_samples = first_sample + count;
    if (!LOAD(&DS->vram_owned) || !LOAD(&DS->rx_enabled))
        return orig;

    const uint32_t wr = LOAD(&DS->rx_wr);
    if (wr - LOAD(&DS->rx_rd) < FXP_RX_SLOTS) {
        struct fxp_rx_slot *s = &AD->rx_slots[wr % FXP_RX_SLOTS];
        s->count = count;
        s->first_sample = first_sample;
        s->capture_us = time_now_us();
        for (uint32_t i = 0u; i < count; ++i)
            s->pcm[i] = (int16_t)frame[2u + i];
        STORE(&DS->rx_wr, wr + 1u);
        if (DS->rx_notify_flgid > 0)
            STOCK_PTR(0x7a1e0u, set_flg_fn)((uint32_t)DS->rx_notify_flgid, DS->rx_notify_bit);
    } else {
        DS->rx_dropped_samples += count;
    }
    return orig;
}

/* Plane 0 RSPI2 RF Scope Capture ISR (hooked @ 0x6044500C): zero VFP */
void fxp_scope_capture(const volatile uint8_t *frame)
{
    STOCK_PTR(0x61394u, stock_scope_fn)(frame);
    if (!DS || DS->magic != FXP_STATE_MAGIC || !frame)
        return;

    const uint32_t seq = DS->scope_total_frames + 1u;
    DS->scope_total_frames = seq;
    if (!LOAD(&DS->vram_owned) || !LOAD(&DS->scope_enabled))
        return;

    const uint32_t wr = LOAD(&DS->scope_wr);
    if (wr - LOAD(&DS->scope_rd) < FXP_SCOPE_SLOTS) {
        struct fxp_scope_frame *s = &AD->scope_slots[wr % FXP_SCOPE_SLOTS];
        s->seq = seq;
        s->capture_us = time_now_us();
        for (uint32_t i = 0u; i < FXP_SCOPE_HDR_BYTES; ++i)
            s->hdr[i] = frame[i];
        for (uint32_t i = 0u; i < FXP_SCOPE_BINS; ++i)
            s->bins[i] = (uint8_t)(255u - frame[FXP_SCOPE_HDR_BYTES + i]);
        s->reserved[0] = s->reserved[1] = s->reserved[2] = 0u;
        STORE(&DS->scope_wr, wr + 1u);
        if (DS->scope_notify_flgid > 0)
            STOCK_PTR(0x7a1e0u, set_flg_fn)((uint32_t)DS->scope_notify_flgid, DS->scope_notify_bit);
    } else {
        DS->scope_dropped_frames++;
    }
}

uint32_t fxp_radio_dma_source(uintptr_t stock)
{
    if (!DS || DS->magic != FXP_STATE_MAGIC || !DS->tx_started_by_us || LOAD(&DS->tx_fault))
        return (uint32_t)stock;
    uint8_t lst = LOAD(&DS->tx_lease_state);
    if (lst != FXP_TX_STATE_KEYED && lst != FXP_TX_STATE_HANG)
        return (uint32_t)stock;
    if (stock != STOCK_SILENCE_ADDR || stock_audio_busy())
        return (uint32_t)stock;
    const uint32_t dma_stat = REG32(STOCK_DMA3_STATUS);
    if (dma_stat & STOCK_DMA3_ERROR) {
        STORE(&DS->tx_fault, 1u);
        return (uint32_t)stock;
    }
    if ((dma_stat & STOCK_DMA3_BUSY) || LOAD(&DS->tx_borrowed) != NULL ||
        REG16(0x607C4012u) <= 0xFFu)
        return (uint32_t)stock;

    const uint32_t rd = LOAD(&DS->tx_rd);
    uint32_t expected = 1u;
    if (rd == LOAD(&DS->tx_wr)) {
        DS->tx_underruns++;
        return (uint32_t)stock;
    }
    if (!__atomic_compare_exchange_n(&DS->tx_dma_state, &expected, 3u, 0,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return (uint32_t)stock;

    const struct fxp_tx_frame *f = &AD->tx_frames[rd % FXP_TX_SLOTS];
    STORE(&DS->tx_borrowed, f);
    return (uint32_t)(uintptr_t)f;
}

void fxp_radio_dma_done(void)
{
    if (!DS || DS->magic != FXP_STATE_MAGIC)
        return;
    const struct fxp_tx_frame *borrowed = LOAD(&DS->tx_borrowed);
    if (!borrowed)
        return;
    const uint32_t dma_stat = REG32(STOCK_DMA3_STATUS);
    if (dma_stat & STOCK_DMA3_ERROR)
        STORE(&DS->tx_fault, 1u);
    if (dma_stat & STOCK_DMA3_BUSY)
        return;
    const uint32_t rd = LOAD(&DS->tx_rd);
    if ((LOAD(&DS->tx_dma_state) & 2u) && borrowed == &AD->tx_frames[rd % FXP_TX_SLOTS]) {
        STORE(&DS->tx_rd, rd + 1u);
        __atomic_fetch_and(&DS->tx_dma_state, ~2u, __ATOMIC_ACQ_REL);
        STORE(&DS->tx_borrowed, NULL);
        if (DS->tx_notify_flgid > 0)
            STOCK_PTR(0x7a1e0u, set_flg_fn)((uint32_t)DS->tx_notify_flgid, DS->tx_notify_bit);
    }
}

int fxp_on_uart_packet(uint8_t *packet, uint32_t length)
{
    if (!packet || !length)
        return 0;
    init_sram_once();
    /* Consume FXP magic-tagged 0x43 CAT responses before stock dispatch. */
    if (packet[0] == FXP_CAT_RESP_CMD && length == FXP_CAT_RESP_BYTES &&
        packet[1] == FXP_CAT_RESP_MAGIC0 && packet[2] == FXP_CAT_RESP_MAGIC1) {
        const uint8_t seq = (uint8_t)(packet[3] & FXP_CAT_SEQ_MASK);
        const uint8_t rflags = packet[4];
        const uint8_t n = (uint8_t)(rflags & FXP_CAT_RLEN_MASK);
        const uint8_t more = (rflags & FXP_CAT_RFLAG_MORE) ? 1u : 0u;
        const uint8_t err = (rflags & FXP_CAT_RFLAG_ERR) ? 1u : 0u;
        if (LOAD(&DS->cat_wait_active) && seq == DS->cat_wait_seq && !LOAD(&DS->cat_resp_done)) {
            if (err) {
                DS->cat_resp_err = 1u;
                DS->cat_resp_len = 0u;
                STORE(&DS->cat_resp_done, 1u);
            } else {
                const uint8_t cnt = (n > FXP_CAT_RESP_CHUNK_MAX) ? FXP_CAT_RESP_CHUNK_MAX : n;
                for (uint8_t i = 0u; i < cnt && DS->cat_resp_len < FXP_CAT_MAX_RESP; ++i)
                    DS->cat_resp_buf[DS->cat_resp_len++] = (char)packet[5u + i];
                if (!more) {
                    DS->cat_resp_err = 0u;
                    STORE(&DS->cat_resp_done, 1u);
                }
            }
            if (LOAD(&DS->cat_resp_done) && DS->cat_flgid > 0)
                STOCK_PTR(0x7a1e0u, set_flg_fn)((uint32_t)DS->cat_flgid, 1u);
        }
        return 1;
    }
    if (!fxp_link_status_frame(packet[0], length))
        return 0;

    if (packet[0] == 0x60u && length > STOCK_CALL_OFFSET + STOCK_CALL_LEN) {
        size_t len = STOCK_CALL_LEN;
        while (len && (packet[STOCK_CALL_OFFSET + len - 1u] == ' ' ||
                       packet[STOCK_CALL_OFFSET + len - 1u] == '\0'))
            --len;
        if (len >= sizeof(DS->my_call))
            len = sizeof(DS->my_call) - 1u;
        mem_copy_fast(DS->my_call, packet + STOCK_CALL_OFFSET, len);
        DS->my_call[len] = '\0';
    }

    uint32_t frx = 0u, ftx = 0u, fa = 0u, fb = 0u;
    mem_copy_fast(&frx, packet + 10u, 4u);
    mem_copy_fast(&ftx, packet + 14u, 4u);
    mem_copy_fast(&fa, packet + 18u, 4u);
    mem_copy_fast(&fb, packet + 22u, 4u);
    DS->vfo_a_hz = fa ? bswap32(fa) : bswap32(frx);
    DS->tx_freq_hz = bswap32(ftx);
    DS->vfo_b_hz = bswap32(fb);
    DS->mode_a_raw = packet[STOCK_VFO_MODE] & 0x1Fu;
    DS->mode_b_raw = packet[STOCK_VFO_MODE + STOCK_VFO_STRIDE] & 0x1Fu;
    DS->vfo_focus = packet[STOCK_VFO_FOCUS] >> 7;
    DS->s_meter_raw = packet[30];
    const unsigned tx_leds = packet[STOCK_STATUS_LEDS] & (STOCK_TX_LED_A | STOCK_TX_LED_B);
    const uint32_t now = time_now_ms();
    if (tx_leds) {
        const unsigned pane = (tx_leds & STOCK_TX_LED_A) ? 0u : STOCK_VFO_STRIDE;
        const unsigned meter = packet[STOCK_VFO_METER + pane] & 7u;
        const unsigned level = packet[STOCK_VFO_METER_LEVEL + pane];
        const int meter_page = (packet[1] & 7u) == STOCK_STATUS_METER_PAGE;
        if (meter_page || meter == STOCK_METER_PO) {
            const unsigned lv = meter_page ? packet[STOCK_STATUS_PO] : level;
            const uint16_t prev = LOAD(&DS->tx_meter_sample[0]);
            if (lv != 0u || !(prev & TX_METER_VALID) || (uint8_t)prev == 0u ||
                now - LOAD(&DS->tx_meter_sample_ms[0]) > 250u) {
                STORE(&DS->tx_meter_sample_ms[0], now);
                STORE(&DS->tx_meter_sample[0], TX_METER_VALID | TX_METER_NATIVE | lv);
            }
        }
        if (meter_page || meter == STOCK_METER_SWR) {
            STORE(&DS->tx_meter_sample_ms[1], now);
            STORE(&DS->tx_meter_sample[1], TX_METER_VALID | TX_METER_NATIVE |
                  (meter_page ? packet[STOCK_STATUS_SWR] : level));
        }
    }
    STORE(&DS->stock_tx, STOCK_TX_SEEN | (tx_leds ? STOCK_TX_ACTIVE : 0u));

    const uint8_t status = packet[FXP_LINK_STATUS_OFFSET];
    if (!(status & FXP_LINK_STATUS_MASK))
        return 0;
    const uint8_t pwr_or_telem = packet[FXP_LINK_POWER_OFFSET];
    const uint8_t flags = packet[FXP_LINK_MODE_FLAGS_OFFSET];

    DS->spa_present = (flags & FXP_LINK_SPA) ? 1u : 0u;
    if ((pwr_or_telem & FXP_TELEM_EXT_BIT) == 0u) {
        if (pwr_or_telem <= 100u) {
            DS->tx_power_tenths = (uint16_t)(DS->spa_present ? (pwr_or_telem * 10u) : pwr_or_telem);
        } else if (pwr_or_telem >= FXP_TELEM_PO_BASE && pwr_or_telem <= FXP_TELEM_PO_MAX) {
            if (tx_leds && (!(LOAD(&DS->tx_meter_sample[0]) & TX_METER_NATIVE) ||
                            now - LOAD(&DS->tx_meter_sample_ms[0]) > TX_METER_HOLD_MS)) {
                const unsigned lv = ((unsigned)(pwr_or_telem - FXP_TELEM_PO_BASE) * 255u + 12u) / 25u;
                const uint16_t prev = LOAD(&DS->tx_meter_sample[0]);
                if (lv != 0u || !(prev & TX_METER_VALID) || (uint8_t)prev == 0u ||
                    now - LOAD(&DS->tx_meter_sample_ms[0]) > 250u) {
                    STORE(&DS->tx_meter_sample_ms[0], now);
                    STORE(&DS->tx_meter_sample[0], TX_METER_VALID | lv);
                }
            }
        }
    } else {
        uint8_t ch = (pwr_or_telem >> FXP_TELEM_CH_SHIFT) & FXP_TELEM_CH_MASK;
        uint8_t v5 = pwr_or_telem & FXP_TELEM_VAL_MASK;
        if (ch == FXP_TELEM_CH_ALC)
            DS->alc_percent = (uint8_t)((v5 * 100u) / 31u);
        else if (ch == FXP_TELEM_CH_SWR) {
            DS->swr_x100 = swr_level_to_x100((unsigned)v5 << 3);
            /* The existing MAIN telemetry carries the stock SWR meter at five bits. */
            if (tx_leds && (!(LOAD(&DS->tx_meter_sample[1]) & TX_METER_NATIVE) ||
                            now - LOAD(&DS->tx_meter_sample_ms[1]) > TX_METER_HOLD_MS)) {
                STORE(&DS->tx_meter_sample_ms[1], now);
                STORE(&DS->tx_meter_sample[1], TX_METER_VALID | (v5 << 3));
            }
        } else if (ch == FXP_TELEM_CH_CW_WPM)
            DS->cw_wpm = (uint8_t)(v5 * 2u);
        else
            DS->vdd_deci_volts = (uint8_t)(70u + v5 * 3u);
    }

    if (flags & FXP_LINK_MODE_TAG) {
        const uint8_t clean_flags = (uint8_t)(flags & ~FXP_LINK_SPA);
        const int is_fxp = ((clean_flags & FXP_LINK_MODE_MASK) == FXP_LINK_MODE_FXP);
        if (!is_fxp)
            DS->exit_retries = 0u;
        if (clean_flags != LOAD(&DS->mode_report)) {
            STORE(&DS->mode_report, clean_flags);
            if (!(is_fxp && DS->exit_retries > 0u))
                STORE(&DS->active_requested, is_fxp ? 1u : 0u);
        }
    }
    DS->rf_status = status;
    DS->tx_phase = status & FXP_LINK_RF_STATE_MASK;
    DS->tx_status_token = (status >> FXP_LINK_TOKEN_SHIFT) & FXP_LINK_TOKEN_MASK;
    DS->tx_status_ms = now;

    /* Strip the retired meter byte if the previous MAIN build is installed. */
    if ((status & FXP_LINK_STATUS_TAG) && (packet[29] & 0x80u)) {
        packet[length - 1u] -= packet[29];
        packet[29] = 0u;
    }
    fxp_link_restore_status(packet, length);
    return 0;
}

/* Keep references to vectors / handlers visible when gc-sections runs */
extern void func_menu_tile(void);
extern void fxp_touch(void);
extern void fxp_ui_loop_hook(void);
extern void fxp_key_send_hook(void);
extern void fxp_enc_hook(void);
extern void fxp_dma_tx_source(void);
extern void fxp_dma_tx_done(void);
extern void fxp_uart_readback(void);
extern void fxp_heap_hook(void);
extern void fxp_pool_hook(void);
extern void fxp_fb_get(void);

const void *const fxp_hook_roots[] __attribute__((section(".fxp_hooks"), used)) = {
    (const void *)func_menu_tile,
    (const void *)fxp_touch,
    (const void *)fxp_panel_hit,
    (const void *)fxp_ui_loop_hook,
    (const void *)fxp_pre_swap,
    (const void *)fxp_key_send_hook,
    (const void *)fxp_enc_hook,
    (const void *)fxp_audio_capture,
    (const void *)fxp_dma_tx_source,
    (const void *)fxp_dma_tx_done,
    (const void *)fxp_uart_readback,
    (const void *)fxp_heap_hook,
    (const void *)fxp_pool_hook,
    (const void *)fxp_fb_get,
    (const void *)fxp_scope_capture,
};
