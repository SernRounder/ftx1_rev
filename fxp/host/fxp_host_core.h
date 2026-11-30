#ifndef FXP_HOST_CORE_H
#define FXP_HOST_CORE_H

#include "../include/fxp_sdk.h"
#include "fxp_tlsf.h"
#include "fxp_gfx.h"
#include "../dsp/fxp_dsp.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    FXP_HOST_MAX_APPS     = 16,
    FXP_HOST_MAX_PAGES    = FXP_UI_MAX_PAGES,   /* 16 */
    FXP_HOST_MAX_SOFTKEYS = 64,
    FXP_HOST_MAX_WIDGETS  = FXP_UI_MAX_WIDGETS, /* 128 */
    FXP_HOST_MAX_STATES   = FXP_UI_MAX_STATES,  /* 128 */
    FXP_HOST_STR_CAP      = 40,
    FXP_HOST_LIST_ROWS    = 48,
    FXP_HOST_LIST_CAP     = 76,
    FXP_HOST_MAX_LISTS    = 3,
    FXP_HOST_MAX_CANVASES = 6,
    FXP_HOST_PICKER_FILES = 256,
    FXP_HOST_PICKER_NAME  = 36,
};

enum fxp_host_screen_state {
    FXP_SCREEN_INACTIVE = 0,
    FXP_SCREEN_LAUNCHER = 1,
    FXP_SCREEN_RUNNING  = 2,
};

enum fxp_host_modal_type {
    FXP_MODAL_NONE     = 0,
    FXP_MODAL_KEYBOARD = 1,
    FXP_MODAL_PICKER   = 2,
    FXP_MODAL_CONFIRM  = 3,
    FXP_MODAL_INFO     = 4,
};

typedef int (*fxp_hal_dir_cb)(const struct fxp_dir_entry *ent, void *user);

/* Platform abstraction implemented by DISPLAY V01-10 firmware OR Windows simulator. */
struct fxp_hal {
    uint32_t (*now_ms)(void);
    uint32_t (*now_us)(void);
    int      (*get_time_sync)(struct fxp_time_sync *out);
    int      (*adjust_utc_ms)(int32_t delta_ms);

    int  (*worker_submit)(uint16_t cb_ev_id, void (*fn)(void *arg), void *arg);
    void (*worker_cancel)(void);
    int  (*worker_is_busy)(void);
    int  (*worker_should_stop)(void);
    void (*get_perf)(struct fxp_perf_stats *out);

    void (*get_radio_state)(struct fxp_radio_state *out);
    int  (*set_freq_hz)(uint8_t vfo, uint64_t hz);
    int  (*set_mode)(uint8_t vfo, uint8_t mode);
    int  (*set_filter_hz)(uint16_t hz);
    int  (*set_tx_power_dw)(uint16_t deciwatts);
    int  (*set_split_hz)(int enabled, uint64_t tx_vfo_hz);
    int  (*cw_key)(int down, uint8_t wpm);
    int  (*cw_send_text)(const char *ascii, uint8_t wpm);
    void (*cw_abort)(void);
    int  (*adjust_radio_dial)(uint8_t dial_id, int32_t steps, char *hud_label, char *hud_val);

    int  (*set_sample_rate)(uint32_t hz);
    void (*rx_enable)(int enabled);
    void (*get_stream_info)(struct fxp_audio_info *out);
    int  (*tx_available)(void);
    int  (*tx_start)(const struct fxp_tx_params *params);
    int  (*tx_end)(void);
    void (*tx_abort)(void);

    void  *(*file_open)(const char *full_path, const char *mode);
    size_t (*file_read)(void *ptr, size_t bytes, void *f);
    size_t (*file_write)(const void *ptr, size_t bytes, void *f);
    int    (*file_close)(void *f);
    int    (*file_remove)(const char *full_path);
    int    (*file_rename)(const char *old_full, const char *new_full);
    int    (*dir_mkdir)(const char *dir_path);
    int    (*file_stat)(const char *full_path, struct fxp_file_stat *out);
    int    (*dir_list)(const char *dir_path, fxp_hal_dir_cb cb, void *user);
    int    (*write_file_async)(uint16_t cb_ev_id, const char *full_path, const char *tmp_full_path,
                               const void *data, size_t bytes);

    int (*qso_log_append)(const struct fxp_qso_record *qso);
    int (*qso_is_worked)(const char *callsign, uint64_t freq_hz, const char *mode_str);
    int (*qso_recent_get)(uint32_t index, struct fxp_qso_record *out);

    const struct fxp_plugin_entry *(*load_plugin_entry)(
        const struct fxp_manifest *manifest, const uint8_t *code, uint32_t code_size,
        const char *fxp_path);
    void (*unload_plugin_entry)(void);

    void (*forward_key)(uint16_t key_code, uint8_t action);
    void (*beep)(uint8_t tone);
    void (*log_msg)(int level, const char *msg);
    void (*on_host_exit)(void);

    int (*swr_open)(uint8_t span_idx);
    int (*swr_start)(uint8_t span_idx);
    int (*swr_stop)(void);
    int (*swr_close)(void);
    int (*swr_poll)(struct fxp_swr_status *out);
};

struct fxp_app_slot {
    struct fxp_manifest manifest;
    char     path[96];
    uint32_t file_bytes;
    uint8_t  valid;
};

struct fxp_list_entry {
    char     text[FXP_HOST_LIST_CAP];
    uint16_t tag_565;
    uint16_t fg_rgb565;
};

struct fxp_list_store {
    uint16_t widget_id;
    uint16_t count;
    uint16_t scroll;
    int16_t  selected;
    struct fxp_list_entry rows[FXP_HOST_LIST_ROWS];
};

struct fxp_canvas_binding {
    uint16_t widget_id;
    uint8_t  dirty;
    uint8_t  format;
    uint16_t w;
    uint16_t h;
    uint32_t gfx_flags;
    void    *pixels;
};

struct fxp_softkey_override {
    uint16_t page_id;
    uint8_t  slot;
    uint8_t  style;
    uint8_t  active;
    char     label[16];
};

struct fxp_rect {
    int16_t x, y;
    int16_t w, h;
};

struct fxp_launcher_scan_buf {
    char     names[FXP_HOST_MAX_APPS][FXP_HOST_PICKER_NAME];
    uint32_t sizes[FXP_HOST_MAX_APPS];
    unsigned count;
};

struct fxp_host_runtime {
    const struct fxp_hal *hal;
    uint8_t *arena_base;
    size_t   arena_bytes;

    uint8_t *ui_store_base;
    size_t   ui_store_cap;
    uint8_t *cfg_fast_base;
    size_t   cfg_fast_cap;
    uint8_t *cfg_vram_base;
    size_t   cfg_vram_cap;
    uint8_t *cfg_extra_vram_base;
    size_t   cfg_extra_vram_cap;

    struct fxp_tlsf_pool pool_fast;
    struct fxp_tlsf_pool pool_vram;

    struct fxp_launcher_scan_buf scan_tmp;
    struct fxp_manifest manifest_tmp;

    uint32_t session_gen;
    uint8_t  screen_state; /* enum fxp_host_screen_state */
    uint8_t  modal_type;   /* enum fxp_host_modal_type */
    uint8_t  dirty_ui;
    uint8_t  dirty_full;
    uint8_t  dirty_valid;
    uint8_t  dirty_topbar;
    uint8_t  pending_exit;
    struct fxp_rect dirty_rect;

    /* Launcher state */
    struct fxp_app_slot apps[FXP_HOST_MAX_APPS];
    uint16_t app_count;
    uint16_t app_selected;
    uint16_t launcher_page;
    char     pinned_plugin_id[20];
    char     last_error[64];

    /* Active plugin */
    struct fxp_manifest           active_manifest;
    const struct fxp_plugin_entry *active_entry;
    uint8_t *ui_blob;
    uint32_t ui_blob_size;

    const struct fxp_ui_bin_header  *ui_hdr;
    const struct fxp_ui_page_def    *ui_pages;
    const struct fxp_ui_softkey_def *ui_softkeys;
    const struct fxp_ui_widget_def  *ui_widgets;
    struct fxp_rect resolved_rects[FXP_HOST_MAX_WIDGETS];

    uint16_t page_stack[8];
    uint8_t  page_depth;
    uint16_t focused_widget_id;
    uint8_t  focus_locked;

    /* State slots bound to widgets */
    int32_t int_states[FXP_HOST_MAX_STATES];
    char    str_states[FXP_HOST_MAX_STATES][FXP_HOST_STR_CAP];

    /* Dynamic lists, softkey overrides, canvases */
    struct fxp_list_store       lists[FXP_HOST_MAX_LISTS];
    struct fxp_canvas_binding   canvases[FXP_HOST_MAX_CANVASES];
    struct fxp_softkey_override softkey_ov[16];

    /* TopBar plugin badge */
    char     badge_text[24];
    uint16_t badge_fg;
    uint16_t badge_bg;

    /* Input routing policy */
    uint8_t  dial_modes[FXP_DIAL_COUNT];
    uint32_t key_passthrough_mask;
    uint8_t  touch_active;
    uint16_t touch_widget_id;

    /* Top bar transient HUD & Toast */
    char     hud_label[12];
    char     hud_val[20];
    uint32_t hud_until_ms;
    char     toast_msg[48];
    uint32_t toast_until_ms;
    uint8_t  hud_was_active;
    uint8_t  toast_was_active;

    /* System Modals */
    uint16_t modal_cb_event;
    char     modal_title[32];
    char     kb_buf[FXP_HOST_STR_CAP];
    uint8_t  kb_len;
    uint8_t  kb_max_len;
    uint32_t kb_flags;
    uint8_t  kb_shift;
    char     kb_macro_row[64];

    char     picker_dir[96];
    char     picker_ext[12];
    char     picker_names[FXP_HOST_PICKER_FILES][FXP_HOST_PICKER_NAME];
    uint32_t picker_sizes[FXP_HOST_PICKER_FILES];
    uint16_t picker_count;
    uint16_t picker_selected;
    uint16_t picker_page;
    void   (*picker_on_highlight)(const char *name, void *user);
    void    *picker_user;

    char     confirm_body[64];

    /* TX & RX guards */
    uint8_t  rx_enabled;
    uint8_t  tx_owned;
    uint8_t  swr_owned;
    uint32_t last_tick_ms;
    struct fxp_radio_state last_radio;
};

/* Core lifecycle */
void fxp_host_init(struct fxp_host_runtime *rt, const struct fxp_hal *hal,
                   void *arena_base, size_t arena_bytes);
void fxp_host_configure_memory(struct fxp_host_runtime *rt,
                               void *ui_base, size_t ui_cap,
                               void *fast_base, size_t fast_cap,
                               void *vram_base, size_t vram_cap);
void fxp_host_set_extra_vram(struct fxp_host_runtime *rt, void *extra_base, size_t extra_cap);
int  fxp_host_add_vram_region(struct fxp_host_runtime *rt, void *base, size_t bytes);
void fxp_host_enter_launcher(struct fxp_host_runtime *rt);
void fxp_host_scan_plugins(struct fxp_host_runtime *rt);
int  fxp_host_launch_slot(struct fxp_host_runtime *rt, unsigned slot_index);
int  fxp_host_launch_by_id(struct fxp_host_runtime *rt, const char *plugin_id);
void fxp_host_stop_active(struct fxp_host_runtime *rt);

/* Worker tick, audio push/pull, async events */
void   fxp_host_tick(struct fxp_host_runtime *rt);
void   fxp_host_push_rx_pcm(struct fxp_host_runtime *rt, const int16_t *pcm,
                            size_t count, uint32_t first_sample, uint32_t dma_irq_us);
size_t fxp_host_pull_tx_pcm(struct fxp_host_runtime *rt, int16_t *pcm_out,
                            size_t max_samples, uint32_t tx_sample_pos);
void   fxp_host_post_event(struct fxp_host_runtime *rt, uint32_t session_gen,
                           uint16_t type, uint16_t id, int32_t param, const char *text);

/* Complete hardware input entrypoints */
void fxp_host_on_touch(struct fxp_host_runtime *rt, int x, int y, uint8_t action);
void fxp_host_on_key(struct fxp_host_runtime *rt, uint16_t key_code, uint8_t action);
void fxp_host_on_dial(struct fxp_host_runtime *rt, uint8_t dial_id, int32_t delta);

/* Layer 5 full/dirty renderer (800x480 RGB565) */
void fxp_host_render(struct fxp_host_runtime *rt, uint16_t *frame_rgb565, unsigned stride_px);
int  fxp_host_render_dirty(struct fxp_host_runtime *rt, uint16_t *frame_rgb565,
                           unsigned stride_px, struct fxp_rect *out_dirty);
int  fxp_host_render_dirty_ex(struct fxp_host_runtime *rt, uint16_t *frame_rgb565,
                              unsigned stride_px, int force_full,
                              const struct fxp_rect *carry_dirty, int carry_topbar,
                              struct fxp_rect *out_cur_dirty,
                              uint8_t *out_cur_valid, uint8_t *out_cur_topbar,
                              uint8_t *out_req_full);

/* Exported SDK api instance bound to runtime */
const struct fxp_host_api *fxp_host_get_api(struct fxp_host_runtime *rt);

uint32_t fxp_crc32(const void *data, size_t len);
size_t   fxp_strnlen(const char *s, size_t maxlen);
void     fxp_strlcpy(char *dst, const char *src, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* FXP_HOST_CORE_H */
