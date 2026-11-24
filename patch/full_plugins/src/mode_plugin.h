#ifndef FTX1_MODE_PLUGIN_H
#define FTX1_MODE_PLUGIN_H

#include <stdint.h>
#include "mode_plugin_slot.h"

enum {
    MODE_PLUGIN_MAGIC = 0x31504d46, /* FMP1 */
    MODE_PLUGIN_ABI = 1,
    MODE_PLUGIN_FT8_ABI = 3,
    MODE_PLUGIN_WAITING = 0,
    MODE_PLUGIN_READY = 1,
    MODE_PLUGIN_ERROR = 2,
    MODE_PLUGIN_UNAVAILABLE = 3,
};

/* Fixed-address DISPLAY V01-10 RX module. The first bytes in the payload
   are this table. All callbacks run in task context. The host owns PCM and
   frame pointers, which expire when the respective calls return.
   The mode is RX-only. The host serializes callbacks.
   The 16 kHz samples come from the original left PCM plane, and `first`
   counts that plane's samples across dropped frames. Keep draw nonblocking
   and write into Layer 5 only. */
struct mode_rx_plugin {
    void (*open)(void *scratch, unsigned bytes);
    void (*receive)(const int16_t *pcm, unsigned count, uint32_t first);
    void (*draw)(uint16_t *frame, unsigned stride);
    void (*close)(void);
};

void mode_plugin_select(unsigned report);
void mode_plugin_unavailable(void);
int mode_plugin_selected(unsigned report);
void mode_plugin_service(void);
int mode_plugin_needs_worker(void);
void ft8_radio_select_plugin(unsigned report);
unsigned mode_plugin_status(unsigned mode);
int mode_plugin_pin(unsigned mode);
void mode_plugin_unpin(void);
int mode_plugin_busy(void);
int mode_plugin_occupied(void);
int mode_plugin_draw(uint16_t *frame, unsigned stride);
unsigned mode_plugin_capture(const volatile uint16_t *, unsigned *metadata);

#endif
