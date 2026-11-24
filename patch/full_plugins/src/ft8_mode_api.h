#ifndef FTX1_FT8_MODE_API_H
#define FTX1_FT8_MODE_API_H

#include "ft8_live.h"
#include "ft8_adif.h"
#include "mode_plugin_slot.h"

/* The native FT8 worker owns the timed RX/TX stream. The
   module supplies the codec and UI. Bump the FT8 file ABI for incompatible
   changes to either table or to the layout of objects passed through it. */
#define FT8_MODE_IMPORTS(X, V) \
    X(unsigned, ft8_fft_backend, (void), ()) \
    V(void, ft8_radio_audio_slot, (const struct ft8_rx_result *p, size_t n, uint32_t t), (p, n, t)) \
    V(void, ft8_radio_auto_rx, (const struct ft8_rx_result *p, size_t n, uint32_t t), (p, n, t)) \
    X(int, ft8_radio_decode_expired, (void), ()) \
    X(int, ft8_radio_decode_pause, (unsigned sleep), (sleep)) \
    X(int, ft8_radio_delta, (uint32_t t, unsigned *slot), (t, slot)) \
    X(int, ft8_radio_full_view, (struct ft8_full_view *view), (view)) \
    X(int, ft8_radio_gps_clock, (void), ()) \
    X(int, ft8_radio_offset_set, (void), ()) \
    X(unsigned, ft8_radio_received_edge, (const struct ft8_rx_result *row, uint32_t t), (row, t)) \
    V(void, ft8_radio_recent_qsos, (struct ft8_recent_qso out[FT8_RECENT_QSOS]), (out)) \
    X(unsigned, ft8_radio_roll_blocks, (uint32_t t), (t)) \
    X(int, ft8_radio_same_call, (const char *text, unsigned offset, const char *call), (text, offset, call)) \
    X(int, ft8_radio_set_clock, (const char *text, unsigned n), (text, n)) \
    X(int, ft8_radio_set_offset, (const char *text, unsigned n), (text, n)) \
    X(int, ft8_radio_time_offset, (void), ()) \
    X(unsigned, ft8_radio_tx_slot, (void), ()) \
    X(int, ft8_radio_worked, (const char *call, size_t n), (call, n)) \
    V(void, ft8_radio_time_label, (char *text, unsigned align), (text, align))

struct ft8_mode_host {
    const struct ft8_radio_api *radio;
    struct ft8_auto_options *auto_options;
#define FT8_MODE_FIELD(result, name, params, args) result (*name) params;
    FT8_MODE_IMPORTS(FT8_MODE_FIELD, FT8_MODE_FIELD)
#undef FT8_MODE_FIELD
};

struct ft8_mode_plugin {
    void (*open)(const struct ft8_mode_host *);
    void (*close)(void);
    struct ft8_arm_api core;
};

#ifdef FT8_MODE_MODULE
extern const struct ft8_mode_host *ft8_mode_host;
#else
extern const struct ft8_mode_host ft8_mode_host;
#define FT8_MODE_CORE (&((const struct ft8_mode_plugin *)MODE_SLOT_BASE)->core)
#endif

#endif
