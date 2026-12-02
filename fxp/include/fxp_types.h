#ifndef FXP_TYPES_H
#define FXP_TYPES_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FXP_ABI_VERSION 0x0201u

enum {
    FXP_SCREEN_W  = 800,
    FXP_SCREEN_H  = 480,
    FXP_TOPBAR_H  = 36,
    FXP_SOFTBAR_H = 48,
    FXP_BODY_Y    = 36,
    FXP_BODY_H    = FXP_SCREEN_H - FXP_TOPBAR_H - FXP_SOFTBAR_H, /* 396 */
    FXP_SOFTBAR_Y = FXP_SCREEN_H - FXP_SOFTBAR_H,                /* 432 */
};

/* Stock DISPLAY NORTi kernel TPRI_MAX = 8 (1 = highest, 8 = lowest).
 * While FXP mode is active, root (UI) is raised from 8 -> FXP_PRIO_UI (6). */
enum fxp_task_prio {
    FXP_PRIO_AUDIO = 4, /* Real-time audio RX/TX feeder */
    FXP_PRIO_HIGH  = 5, /* Optional high-priority helper (above UI) */
    FXP_PRIO_UI    = 6, /* Stock root / plugin main loop context */
    FXP_PRIO_IO    = 7, /* Asynchronous FatFs / SD helpers */
    FXP_PRIO_BG    = 8, /* Background DSP compute (yields cleanly to UI) */
};

enum {
    FXP_FLG_WAIT_OR  = 0u, /* TWF_ORW */
    FXP_FLG_WAIT_AND = 1u, /* TWF_ANDW */
    FXP_FLG_WAIT_CLR = 2u, /* TWF_CLR */
    FXP_WAIT_FOREVER = 0xFFFFFFFFu,
};

/* Hardware arena & elastic plugin slot constants (32 KiB L2 PT + EXT + DS). */
enum {
    FXP_PLUGIN_LOAD_BASE = 0x60100000u,
    FXP_PLUGIN_MIN_SLOT  = 0x00010000u, /* 64 KiB minimum elastic code slot */
    FXP_PLUGIN_MAX_IMAGE = 0x00060000u, /* 384 KiB maximum elastic code slot */
};

enum fxp_mem_span_flags {
    FXP_MEM_FAST_SRAM  = 1u << 0, /* Zero-wait internal WB SRAM (~208 KiB) */
    FXP_MEM_MAIN_VRAM  = 1u << 1, /* Main reclaimed WB VRAM after code slot */
    FXP_MEM_EXTRA_VRAM = 1u << 2, /* Reclaimed L4-A tail WB VRAM (272 KiB @ 0x600BC000) */
};

struct fxp_mem_span {
    void    *base;  /* 32-byte aligned start address */
    size_t   bytes; /* Usable capacity in bytes */
    uint32_t flags; /* enum fxp_mem_span_flags */
};

enum fxp_pixel_format {
    FXP_FMT_RGB565   = 0,
    FXP_FMT_INDEXED8 = 1,
};

struct fxp_surface {
    void    *pixels;
    uint16_t width;
    uint16_t height;
    uint16_t stride_px;
    uint8_t  format; /* enum fxp_pixel_format */
    uint8_t  flags;
};

struct fxp_fb_buf {
    struct fxp_surface surf;      /* Current invisible back buffer (800x480 RGB565) */
    uint8_t            buffer_id; /* 0 = L5_FB_A, 1 = L5_FB_B */
    uint8_t            reserved[3];
};

enum fxp_gfx_flags {
    FXP_GFX_OPAQUE             = 0u,
    FXP_GFX_TRANSPARENT        = 1u << 0, /* Skip background fill when drawing text/glyphs */
    FXP_CANVAS_SCALE_BILINEAR  = 1u << 3, /* Bilinear 16.16 fixed-point scaling */
};

#define FXP_RGB565(r, g, b) \
    ((uint16_t)((((unsigned)(r) & 0xF8u) << 8) | (((unsigned)(g) & 0xFCu) << 3) | (((unsigned)(b) & 0xF8u) >> 3)))

enum fxp_palette_colors {
    FXP_COL_TRANSPARENT = 0x0000u, /* Symbolic only when FXP_GFX_TRANSPARENT is used */
    FXP_COL_BLACK       = 0x0000u, /* True black: hardware L5 Chroma-Key disabled while active */
    FXP_COL_BG          = 0x0862u, /* Deep midnight navy #080C10 */
    FXP_COL_TOPBAR      = 0x10A3u, /* Dark slate bar */
    FXP_COL_PANEL       = 0x18E4u, /* Card surface */
    FXP_COL_PANEL_ALT   = 0x2125u, /* Raised control background */
    FXP_COL_BORDER      = 0x39E9u, /* Crisp steel border */
    FXP_COL_FOCUS       = 0xFD20u, /* Yaesu-style amber highlight */
    FXP_COL_ACCENT      = 0x05BFu, /* Cyan-blue active accent */
    FXP_COL_GREEN       = 0x2689u, /* RX / OK / active green */
    FXP_COL_AMBER       = 0xFD60u, /* Warning / hold amber */
    FXP_COL_RED         = 0xE186u, /* TX / danger red */
    FXP_COL_TEXT        = 0xFFFFu, /* Primary white text */
    FXP_COL_MUTED       = 0x9CF3u, /* Secondary gray text */
};

enum fxp_input_type {
    FXP_IN_TOUCH = 1,
    FXP_IN_KEY   = 2,
    FXP_IN_DIAL  = 3,
};

struct fxp_input_event {
    uint8_t  type;   /* enum fxp_input_type */
    uint8_t  action; /* touch/key action */
    uint16_t code;   /* key_code or dial_id */
    int16_t  x;      /* touch x (0..799) */
    int16_t  y;      /* touch y (0..479) */
    int16_t  delta;  /* dial signed delta */
};

enum fxp_tx_state {
    FXP_TX_STATE_IDLE       = 0,
    FXP_TX_STATE_ARMED      = 1,
    FXP_TX_STATE_REQUESTING = 2,
    FXP_TX_STATE_KEYED      = 3,
    FXP_TX_STATE_HANG       = 4,
    FXP_TX_STATE_DRAINING   = 5,
    FXP_TX_STATE_COOLDOWN   = 6,
    FXP_TX_STATE_FAULT      = 7,
};

enum fxp_radio_mode_id {
    FXP_MODE_LSB    = 0,
    FXP_MODE_USB    = 1,
    FXP_MODE_CW_L   = 2,
    FXP_MODE_CW_U   = 3,
    FXP_MODE_AM     = 4,
    FXP_MODE_AM_N   = 5,
    FXP_MODE_FM     = 6,
    FXP_MODE_FM_N   = 7,
    FXP_MODE_DATA_L = 8,
    FXP_MODE_DATA_U = 9,
    FXP_MODE_C4FM   = 10,
    FXP_MODE_D_FM_N = 11,
};

struct fxp_datetime {
    uint16_t year;
    uint8_t  month;
    uint8_t  day;
    uint8_t  hour;
    uint8_t  min;
    uint8_t  sec;
    uint8_t  gps_locked;
    uint16_t ms;
    uint8_t  time_source; /* 0=RTC, 1=GPS, 2=FT8_SYNC */
    uint8_t  reserved;
};
_Static_assert(sizeof(struct fxp_datetime) == 12, "fxp_datetime wire size");

struct fxp_time_sync {
    uint64_t utc_us;
    uint32_t mono_us;
    int32_t  drift_ppb;
    uint8_t  source;   /* 0=RTC, 1=GPS, 2=FT8_SYNC */
    uint8_t  locked;
    uint8_t  reserved[2];
};

struct fxp_audio_info {
    uint32_t sample_rate_hz;
    uint32_t rx_total_samples;
    uint32_t rx_dropped_samples;
    uint32_t tx_underruns;
    uint16_t rx_ring_avail_slots;
    uint16_t tx_ring_free_samples;
};

struct fxp_tx_params {
    uint64_t target_utc_us;  /* 0=immediate; >0=scheduled UTC boundary */
    uint16_t ptt_lead_ms;    /* lead time before boundary (30..50 ms) */
    uint16_t hang_ms;        /* PA hang time after buffer empties (CW) */
    uint32_t max_lease_ms;   /* maximum single TX lease duration */
    uint16_t max_swr_x100;   /* auto-protect threshold (0=default 300 => 3.00) */
    uint16_t reserved;
};

struct fxp_dir_entry {
    char     name[48];
    uint32_t size;
    uint8_t  is_dir;
    uint8_t  reserved[3];
};

struct fxp_file_stat {
    uint32_t size;
    uint8_t  is_dir;
    uint8_t  exists;
    uint16_t reserved;
};

struct fxp_radio_state {
    uint64_t vfo_a_hz;
    uint64_t vfo_b_hz;
    uint64_t tx_vfo_hz;
    int32_t  gps_lat_e6;
    int32_t  gps_lon_e6;
    uint16_t filter_hz;
    uint16_t cw_pitch_hz;
    uint16_t tx_power_deciwatts;
    uint16_t swr_x100;
    int16_t  s_dbm;
    uint8_t  active_vfo; /* 0=VFO-A, 1=VFO-B */
    uint8_t  mode;       /* enum fxp_radio_mode_id */
    uint8_t  s_meter_raw;
    uint8_t  af_vol;     /* 0..100 */
    uint8_t  sql_level;  /* 0..100 */
    uint8_t  is_tx;      /* 0=RX, 1=TX */
    uint8_t  alc_percent;
    uint8_t  vdd_deci_volts;
    uint8_t  gps_valid;
    uint8_t  tx_inhibited;
    uint8_t  cw_wpm;
    uint8_t  cw_tx_queued;
    uint8_t  split_enabled;
    uint8_t  spa_present;
    char     my_call[16];
    char     my_grid[8];
};
_Static_assert(sizeof(struct fxp_radio_state) == 80, "fxp_radio_state wire size");

struct fxp_qso_record {
    uint64_t freq_hz;
    uint32_t utc_unix_s;
    uint16_t tx_power_dw;
    uint8_t  band_id;
    uint8_t  reserved;
    char     callsign[16];
    char     grid[8];
    char     my_grid[8];
    char     mode[12];
    char     rst_sent[8];
    char     rst_rcvd[8];
    char     comment[44];
};
_Static_assert(sizeof(struct fxp_qso_record) == 120, "fxp_qso_record wire size");

enum fxp_swr_span {
    FXP_SWR_SPAN_50K  = 0, /* 50 kHz  (500 Hz/step, 101 pts) */
    FXP_SWR_SPAN_100K = 1, /* 100 kHz (1 kHz/step, 101 pts)  */
    FXP_SWR_SPAN_500K = 2, /* 500 kHz (5 kHz/step, 101 pts)  */
    FXP_SWR_SPAN_1M   = 3, /* 1 MHz   (10 kHz/step, 101 pts) */
};

struct fxp_swr_status {
    uint8_t  hw_open;
    uint8_t  state;          /* 0=IDLE, 1=RUNNING, 2=DONE/STOPPING */
    uint8_t  point;          /* 0..100 */
    uint8_t  span_idx;       /* 0..3 */
    uint8_t  error_code;
    uint8_t  reserved[3];
    uint64_t center_hz;
    uint16_t vswr_x100[101];
};

enum {
    FXP_SCOPE_HDR_BYTES = 25u,
    FXP_SCOPE_BINS      = 800u,
};

struct fxp_scope_frame {
    uint32_t seq;                          /* monotonic RSPI2 capture sequence */
    uint32_t capture_us;                   /* monotonic microsecond timestamp */
    uint8_t  hdr[FXP_SCOPE_HDR_BYTES];     /* raw RSPI2 +0x00..+0x18 header */
    uint8_t  bins[FXP_SCOPE_BINS];         /* 0..255 RF amplitude (~raw), center ~399/400 */
    uint8_t  reserved[3];
};
_Static_assert(sizeof(struct fxp_scope_frame) == 836, "fxp_scope_frame size");

#ifdef __cplusplus
}
#endif

#endif /* FXP_TYPES_H */
