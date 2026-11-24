#include <stdint.h>
#include "custom_mode_ui.h"
#ifdef FT8_LIVE
#include "ft8_live.h"
#include "ft8_locator.h"
#include "ft8_ui_layout.h"
#endif
#if defined(FT8_CUSTOM_MODES) && !defined(FT8_MODE_PLUGINS)
#include "cw_panel.h"
#endif
#ifdef FT8_MODE_PLUGINS
#include "mode_plugin.h"
#include "cw_plugin_ui.h"
#include "ft8_softkey.h"
#endif
#ifdef FT8_STACK_PROBE
#include "ft8_stack_probe.h"
#endif

#define STOCK_BASE 0x60400000u
#define STOCK(offset, type) ((type)(STOCK_BASE + (offset)))

typedef unsigned u32;
typedef uint8_t u8;
typedef uint16_t u16;

void ft8_touch(u32 pressed, u32 event); /* ft8_touch.S trampoline */

typedef void (*void_fn)(void);
typedef void *(*frame_fn)(u32);
typedef void (*fill_fn)(void *, u32, u32, u32, u32, u32);
typedef void (*text_fn)(void *, const u16 *, u32, u32, u32, u32, u32,
                        u32, u32, u32, u32, u32);

enum {
    EVENT_BACK = 0x1134,
    EVENT_LOCAL_NOOP = 0x1135,
    DRAW_NONE = 0,
    DRAW_FT8_DOCK = 1,
    DRAW_FT8_FULL = 2,
    DRAW_CW_DOCK = 3,
    DRAW_SSTV = 4,
    DRAW_CW_PANEL = 5,
    SCREEN_W = 800,
    SCREEN_H = 480,
#ifndef FT8_MODE_PLUGINS
    CW_DOCK_H = 42,
    CW_DOCK_Y = 420 - CW_DOCK_H,
#endif
};

#define LAYER (*(const volatile u32 *)0x607c4bb0u)

#ifndef FT8_RADIO
struct rect {
    u16 x, y, w, h;
};
static const struct rect back = {580, 113, 110, 34};
#ifdef FT8_LIVE
static const struct rect page = {50, 108, 700, 304};
#else
static const struct rect page = {101, 108, 599, 304};
#endif
#endif

/* The linker includes this initialized state in the image, inside the loaded hole. */
static volatile u32 requested __attribute__((section(".data.ft8"))) = 0;
static volatile u32 pending_back __attribute__((section(".data.ft8"))) = 0;
static u32 displayed __attribute__((section(".data.ft8"))) = DRAW_NONE;
static u32 repaint __attribute__((section(".data.ft8"))) = 1;
#ifdef FT8_RADIO
static u32 swallow_back_release __attribute__((section(".data.ft8"))) = 0;
static u32 pending_touch_close __attribute__((section(".data.ft8"))) = 0;
static u32 back_owner __attribute__((section(".data.ft8"))) = 0;
static struct custom_mode_selection selection __attribute__((section(".data.ft8"))) = {0};
#ifdef FT8_MODE_PLUGINS
static volatile u32 sstv_requested __attribute__((section(".data.ft8"))) = 0;
static volatile u32 cw_requested __attribute__((section(".data.ft8"))) = 0;
#endif
#endif
static const void *last_frame __attribute__((section(".data.ft8"))) = 0;

#ifdef FT8_LIVE
#ifdef FT8_RADIO
static struct ft8_live_view *live_view __attribute__((section(".data.ft8"))) = NULL;
#define SCREEN_VIEW live_view
#else
static struct ft8_live_view live_view __attribute__((section(".data.ft8"))) = {0};
#define SCREEN_VIEW (&live_view)
#endif
static u32 live_revision[4] __attribute__((section(".data.ft8"))) = {0, 0, 0, 0};
#endif

#ifdef FT8_RX_PROBE
static volatile u32 rx_frames __attribute__((section(".data.ft8"))) = 0;
static volatile u32 rx_count __attribute__((section(".data.ft8"))) = 0;
static u32 drawn_frames __attribute__((section(".data.ft8"))) = 0;

#define TAIL_PROBE (*(const volatile u32 *)0x606c2fc0u)

/* Called at the stock DMA completion path. Count headers only, without consuming
   stock messages, changing the producer flags or copying from the DMA buffer. */
u32 ft8_audio_probe(const volatile u16 *frame)
{
    typedef u32 (*set_frame_fn)(const volatile u16 *);
    const u32 metadata = STOCK(0x450b4, set_frame_fn)(frame);
    if (requested) {
        rx_count = frame[0];
        rx_frames++;
    }
    return metadata;
}
#endif

#ifdef FT8_RADIO
static int ft8_touch_eligible(void)
{
    return requested && custom_mode_visible();
}

/* The stock touch task calls this for every calibrated coordinate. */
u32 ft8_panel_hit(u32 x, u32 y, u16 *detail)
{
    if (ft8_touch_eligible()) {
#ifdef FT8_MODE_PLUGINS
        if (!mode_plugin_pin(FT8_LINK_MODE_FT8)) {
            *detail = 0;
            return ft8_back_softkey_hit(x, y) ? EVENT_BACK : EVENT_LOCAL_NOOP;
        }
#endif
        u32 event = ft8_live_hit(x, y);
#ifdef FT8_MODE_PLUGINS
        mode_plugin_unpin();
#endif
        if (!event)
            event = EVENT_LOCAL_NOOP;
        *detail = 0;
        return event;
    }
#ifdef FT8_MODE_PLUGINS
    if (sstv_requested && custom_mode_visible()) {
        if (ft8_back_softkey_hit(x, y)) {
            *detail = 0;
            return EVENT_BACK;
        }
        if (y < FT8_SOFT_Y) {
            *detail = 0;
            return EVENT_LOCAL_NOOP;
        }
        /* SSTV only replaces the first softkey. Let stock resolve the rest. */
        return STOCK(0xc61e0, u32 (*)(u32, u32, u16 *))(x, y, detail);
    }
    if (cw_requested && custom_mode_visible()) {
        *detail = 0;
        if (x - CW_BACK_X < CW_BACK_W && y - CW_BACK_Y < CW_BACK_H)
            return EVENT_BACK;
        /* The panel consumes touches so MAIN never tunes behind it; the
           spectrum to the right keeps its stock drag handling. */
        if (x - CW_PANEL_X < CW_PANEL_W && y - CW_PANEL_Y < CW_PANEL_H)
            return EVENT_LOCAL_NOOP;
        return STOCK(0xc61e0, u32 (*)(u32, u32, u16 *))(x, y, detail);
    }
#endif
#if defined(FT8_CUSTOM_MODES) && !defined(FT8_MODE_PLUGINS)
    return cw_panel_hit(x, y, detail);
#else
    return STOCK(0xc61e0, u32 (*)(u32, u32, u16 *))(x, y, detail);
#endif
}
#endif

int ft8_local_touch(u32 pressed, u32 event)
{
#ifdef FT8_RADIO
    if (event == EVENT_BACK && !pressed && swallow_back_release) {
        swallow_back_release = 0;
        return 1;
    }
    if (requested) {
        if (!ft8_touch_eligible())
            return 0;
        if (event - 0x1200u < 0x200) {
#ifdef FT8_MODE_PLUGINS
            if (mode_plugin_pin(FT8_LINK_MODE_FT8)) {
                ft8_live_touch(pressed, event, SCREEN_VIEW);
                mode_plugin_unpin();
            }
#else
            ft8_live_touch(pressed, event, SCREEN_VIEW);
#endif
            return 1;
        }
        if (event == EVENT_BACK) {
            if (pressed) {
#ifdef FT8_MODE_PLUGINS
                int back_inside = 0;
                if (mode_plugin_pin(FT8_LINK_MODE_FT8)) {
                    back_inside = ft8_live_back();
                    mode_plugin_unpin();
                }
#else
                const int back_inside = ft8_live_back();
#endif
                if (!back_inside) {
                    requested = 0;
                    __atomic_store_n(&pending_touch_close, 1u, __ATOMIC_RELEASE);
                    swallow_back_release = 1;
                }
            }
            return 1;
        }
        if (event == EVENT_LOCAL_NOOP)
            return 1;
        return 0;
    }
#ifdef FT8_MODE_PLUGINS
    if (sstv_requested && custom_mode_visible()) {
        if (event == EVENT_BACK && pressed) {
            sstv_requested = 0;
            __atomic_store_n(&pending_touch_close, 1u, __ATOMIC_RELEASE);
            swallow_back_release = 1;
        }
        return event == EVENT_BACK || event == EVENT_LOCAL_NOOP;
    }
    if (cw_requested && custom_mode_visible()) {
        if (event == EVENT_BACK && pressed) {
            cw_requested = 0;
            __atomic_store_n(&pending_touch_close, 1u, __ATOMIC_RELEASE);
            swallow_back_release = 1;
        }
        return event == EVENT_BACK || event == EVENT_LOCAL_NOOP;
    }
#endif
#if defined(FT8_CUSTOM_MODES) && !defined(FT8_MODE_PLUGINS)
    const int consumed = cw_local_touch(pressed, event);
    if (consumed && pressed)
        __atomic_store_n(&pending_touch_close, 1u, __ATOMIC_RELEASE);
    return consumed;
#else
    return 0;
#endif
#else
    if (!requested || !custom_mode_visible())
        return 0;
#ifdef FT8_LIVE
    if (event - 0x1200u < 0x100) {
        ft8_live_touch(pressed, event, SCREEN_VIEW);
        return 1;
    }
#endif
    if (event == EVENT_BACK || event == EVENT_LOCAL_NOOP) {
        if (pressed && event == EVENT_BACK) {
#ifdef FT8_LIVE
            if (ft8_live_back())
                return 1;
#endif
            requested = 0;
        }
        return 1;
    }
    return 0;
#endif
}

void ft8_key_send_hook(const u8 *pkt, u32 len)
{
    if (len == 5 && pkt[0] == 0xe0 && pkt[2] == 0x03 && pkt[3] == 0x0a) {
#ifdef FT8_RADIO
        const int ft8_ok = ft8_touch_eligible()
#ifdef FT8_MODE_PLUGINS
                           || (sstv_requested && custom_mode_visible())
                           || (cw_requested && custom_mode_visible())
#endif
                           ;
#if defined(FT8_CUSTOM_MODES) && !defined(FT8_MODE_PLUGINS)
        const int cw_ok = !ft8_ok && cw_visible();
#else
        const int cw_ok = 0;
#endif
        const unsigned route = custom_mode_back_route(&back_owner, pkt[1],
                                                     ft8_ok || cw_ok ? selection.state : 0);
        if (route) {
            if (pkt[1] == 0)
                __atomic_store_n(&pending_back, route, __ATOMIC_RELEASE);
            return;
        }
#else
        if (requested && custom_mode_visible()) {
            if (pkt[1] == 0)
                __atomic_store_n(&pending_back, 1u, __ATOMIC_RELEASE);
            return;
        }
#endif
    }
    STOCK(0x14a1c, void (*)(const u8 *, u32))(pkt, len);
}

static void sized_text(void *frame, const char *label, u32 x, u32 y,
                       u32 bg, u32 align, u32 size)
{
#ifdef FT8_LIVE
    u16 glyphs[48];
#else
    u16 glyphs[32];
#endif
    u32 n = 0;
    while (n < sizeof(glyphs) / sizeof(glyphs[0]) && label[n]) {
        glyphs[n] = (u8)label[n];
        n++;
    }
    STOCK(0x23d64, text_fn)(frame, glyphs, n, size, size, 0xffff, bg, x, y, align, 0, 1);
}

static void text(void *frame, const char *label, u32 x, u32 y, u32 bg, u32 align)
{
    sized_text(frame, label, x, y, bg, align, 25);
}

#ifndef FT8_RADIO
static void fill(void *frame, const struct rect *r, u32 color)
{
    STOCK(0x625a0, fill_fn)(frame, color, r->y, r->x, r->w, r->h);
}
#endif

#if defined(FT8_RX_PROBE) || defined(FT8_STACK_PROBE)
static char *append_u32(char *dest, u32 value)
{
    char reverse[10];
    unsigned n = 0;
    do {
        reverse[n++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    while (n)
        *dest++ = reverse[--n];
    *dest = 0;
    return dest;
}
#endif

#ifdef FT8_STACK_PROBE
int ft8_stack_probe_arm(void);

static u32 stack_probe_low __attribute__((section(".data.ft8"))) = FTX1_STACK_PROBE_END;
static u32 stack_probe_refresh __attribute__((section(".data.ft8"))) = 0;
/* Zero until armed, positive after painting, negative if the runtime checks fail. */
static int stack_probe_state __attribute__((section(".data.ft8"))) = 0;

static void update_stack_probe(void)
{
    if (!stack_probe_state)
        stack_probe_state = ft8_stack_probe_arm() ? 1 : -1;
    if (stack_probe_state < 0 || (stack_probe_refresh++ & 31))
        return;

    for (u32 address = FTX1_STACK_PROBE_BOTTOM; address < stack_probe_low; address += 4) {
        if (*(const volatile u32 *)address != (address ^ FTX1_STACK_PROBE_PATTERN)) {
            stack_probe_low = address;
            repaint = 1;
            break;
        }
    }
}

static char *append_stack_text(char *dest, const char *suffix)
{
    while (*suffix)
        *dest++ = *suffix++;
    return dest;
}

static void draw_stack_probe(void *frame)
{
    const char *status = "STACK PROBE UNAVAILABLE";
    char line[38] = "STACK ";
    if (stack_probe_state > 0) {
        char *p = line + 6;
        if (stack_probe_low == FTX1_STACK_PROBE_END)
            p = append_stack_text(p, "<=");
        else if (stack_probe_low == FTX1_STACK_PROBE_BOTTOM)
            p = append_stack_text(p, ">=");
        p = append_u32(p, FTX1_STOCK_SVC_STACK_TOP - stack_probe_low);
        p = append_stack_text(p, "B  GAP ");
        if (stack_probe_low == FTX1_STACK_PROBE_END)
            p = append_stack_text(p, ">=");
        else if (stack_probe_low == FTX1_STACK_PROBE_BOTTOM)
            p = append_stack_text(p, "<=");
        if (stack_probe_low < FTX1_OLD_FT8_STACK_TOP)
            *p++ = '-';
        const u32 gap = stack_probe_low >= FTX1_OLD_FT8_STACK_TOP
            ? stack_probe_low - FTX1_OLD_FT8_STACK_TOP : FTX1_OLD_FT8_STACK_TOP - stack_probe_low;
        p = append_u32(p, gap);
        *p++ = 'B';
        *p = 0;
        status = line;
    }
    enum { Y = FT8_SESSION_Y + 23, BG = 0x2104 };
    STOCK(0x625a0, fill_fn)(frame, BG, Y, 0, FT8_SCREEN_W, FT8_SOFT_Y - Y);
    sized_text(frame, status, 9, Y + 4, BG, 1, 15);
}
#endif

static void draw_page(void *frame)
{
#ifdef FT8_RADIO
    /* The frequency readout and meters on the main layer remain visible. */
    STOCK(0xbdd61, void (*)(void *, u32))(frame, FT8_SCREEN_W * FT8_SCREEN_H * sizeof(u16));
    if (live_view) {
#ifdef FT8_MODE_PLUGINS
        if (mode_plugin_pin(FT8_LINK_MODE_FT8)) {
            ft8_live_draw(frame, live_view);
            mode_plugin_unpin();
        }
#else
        ft8_live_draw(frame, live_view);
#endif
    } else {
        STOCK(0x625a0, fill_fn)(frame, 0x3186, FT8_SOFT_Y, 0, FT8_SCREEN_W, FT8_SOFT_H);
#ifdef FT8_MODE_PLUGINS
        const unsigned state = mode_plugin_status(FT8_LINK_MODE_FT8);
        const char *status = state == MODE_PLUGIN_ERROR ? "FT8.BIN MISSING OR INVALID" :
                             state == MODE_PLUGIN_UNAVAILABLE || state == MODE_PLUGIN_READY ?
                             "FT8 OFFLINE" : "FT8 LOADING";
        text(frame, status, 12, FT8_SOFT_Y + 12, 0x3186, 1);
#else
        text(frame, "FT8 OFFLINE", 12, FT8_SOFT_Y + 12, 0x3186, 1);
#endif
    }
#else
    fill(frame, &page, 0x3186);
    fill(frame, &back, 0x1f);
    text(frame, "FT8 RX", page.x + 20, page.y + 11, 0x3186, 1);
    text(frame, "BACK", back.x + back.w / 2, back.y + (back.h - 24) / 2, 0x1f, 0);
#ifdef FT8_LIVE
    if (!ft8_live_draw(frame, SCREEN_VIEW))
        text(frame, "DECODER NOT LOADED", page.x + 20, page.y + 68, 0x3186, 1);
#else
    text(frame, "RECEIVE SCREEN", page.x + 20, page.y + 68, 0x3186, 1);
#ifdef FT8_RX_PROBE
    char frames[22] = "FRAMES: ";
    char count[24] = "HEADER COUNT: ";
    drawn_frames = rx_frames;
    append_u32(frames + 8, drawn_frames);
    append_u32(count + 14, rx_count);
    text(frame, frames, page.x + 20, page.y + 105, 0x3186, 1);
    text(frame, count, page.x + 20, page.y + 142, 0x3186, 1);
    text(frame, TAIL_PROBE == 0x50385446u ? "TAIL: PRESENT" : "TAIL: MISSING",
         page.x + 20, page.y + 179, 0x3186, 1);
#else
    text(frame, "DECODER OFFLINE", page.x + 20, page.y + 107, 0x3186, 1);
#endif
#endif
#endif
}

static void clear_overlay_buffers(u32 y, u32 h)
{
    typedef void (*zero_fn)(void *, u32);
    for (u32 idx = 3; idx <= 4; ++idx) {
        u16 *const buf = STOCK(0x448b8, frame_fn)(idx);
        if (buf)
            STOCK(0xbdd61, zero_fn)(buf + y * SCREEN_W, h * SCREEN_W * sizeof(u16));
    }
}

/* Apply MAIN's selection against the newly committed stock UI state. */
void ft8_ui_worker(void)
{
    STOCK(0x41ff8, void_fn)();
#ifdef FT8_RADIO
    const unsigned state = ft8_radio_mode();
    const unsigned mode = state & FT8_LINK_MODE_MASK;
    const unsigned back_req = __atomic_exchange_n(&pending_back, 0u, __ATOMIC_ACQ_REL);
    const unsigned touch_close = __atomic_exchange_n(&pending_touch_close, 0u, __ATOMIC_ACQ_REL);
    const int swr = swr_scan_active();
    /* UART readback can lead the UI queue when leaving SWR. Apply the new
       active selection once the stock EXIT key has left the bottom bar. */
    if ((!swr || mode == FT8_LINK_MODE_NONE) && custom_mode_update(&selection, state)) {
#ifdef FT8_MODE_PLUGINS
        if (requested)
            ft8_live_set_active(0);
#endif
        requested = !swr && mode == FT8_LINK_MODE_FT8;
#ifdef FT8_MODE_PLUGINS
        sstv_requested = !swr && mode == FT8_LINK_MODE_SSTV;
        cw_requested = !swr && mode == FT8_LINK_MODE_CW;
#endif
#if defined(FT8_CUSTOM_MODES) && !defined(FT8_MODE_PLUGINS)
        if (!requested)
            ft8_live_set_active(0);
        cw_set_active(!swr && mode == FT8_LINK_MODE_CW);
#endif
        repaint = 1;
    } else if (touch_close) {
        custom_mode_close(&selection);
    } else if (back_req && back_req == selection.state && !swr) {
        if (requested) {
            if (!ft8_live_back()) {
                requested = 0;
                custom_mode_close(&selection);
            }
            repaint = 1;
        }
#ifdef FT8_MODE_PLUGINS
        else if (sstv_requested) {
            sstv_requested = 0;
            custom_mode_close(&selection);
        }
        else if (cw_requested) {
            cw_requested = 0;
            custom_mode_close(&selection);
        }
#endif
#if defined(FT8_CUSTOM_MODES) && !defined(FT8_MODE_PLUGINS)
        else if (mode == FT8_LINK_MODE_CW && !selection.closing) {
            cw_set_active(0);
            custom_mode_close(&selection);
        }
#endif
    }
    if (swr)
        requested = 0;
#ifdef FT8_MODE_PLUGINS
    if (swr) {
        sstv_requested = 0;
        cw_requested = 0;
    }
    ft8_radio_select_plugin(requested || sstv_requested || cw_requested ? selection.state : 0);
#endif
    const u32 ft8_on = requested;
    ft8_live_set_active(ft8_on != 0);
    live_view = ft8_on ? ft8_live_screen() : 0;
#if defined(FT8_CUSTOM_MODES) && !defined(FT8_MODE_PLUGINS)
    cw_sync(ft8_on != 0 || swr);
#endif
    custom_mode_retry_close(&selection);
#else
    const unsigned back_req = __atomic_exchange_n(&pending_back, 0u, __ATOMIC_ACQ_REL);
    if (back_req && requested) {
#ifdef FT8_LIVE
        if (!ft8_live_back())
#endif
            requested = 0;
        repaint = 1;
    }
#ifdef FT8_LIVE
    ft8_live_set_active(requested != 0);
#endif
#endif
}

/* Hooked at 0x043AE8 inside the UI loop immediately before 0x604B0BAC -> 0x60460B44.
   All FT8/CW_DEC drawing and wipe recovery happen here before VDC5 buffer swap. */
void ft8_pre_swap(void)
{
    const int swr = swr_scan_active();
    const int clear = !swr && custom_mode_visible();
    if (swr || clear) {
        u32 next = DRAW_NONE;
        if (requested && clear) {
#ifdef FT8_RADIO
            next = ft8_live_fullscreen() ? DRAW_FT8_FULL : DRAW_FT8_DOCK;
#else
            next = DRAW_FT8_FULL;
#endif
        }
#ifdef FT8_MODE_PLUGINS
        else if (sstv_requested && clear) {
            next = DRAW_SSTV;
        }
        else if (cw_requested && clear) {
            next = DRAW_CW_PANEL;
        }
#elif defined(FT8_CUSTOM_MODES)
        else if (!requested && cw_visible()) {
            next = DRAW_CW_DOCK;
        }
#endif
        const u32 previous = displayed;
        if ((previous == DRAW_FT8_FULL || previous == DRAW_FT8_DOCK) &&
            next != DRAW_FT8_FULL && next != DRAW_FT8_DOCK) {
            clear_overlay_buffers(0, SCREEN_H);
            displayed = DRAW_NONE;
            last_frame = 0;
        }
#if defined(FT8_CUSTOM_MODES) && !defined(FT8_MODE_PLUGINS)
        else if (previous == DRAW_CW_DOCK && next != DRAW_CW_DOCK) {
            clear_overlay_buffers(CW_DOCK_Y, CW_DOCK_H);
            displayed = DRAW_NONE;
            last_frame = 0;
        }
#endif
#ifdef FT8_MODE_PLUGINS
        else if (previous == DRAW_SSTV && next != DRAW_SSTV) {
            clear_overlay_buffers(0, SCREEN_H);
            displayed = DRAW_NONE;
            last_frame = 0;
        }
        else if (previous == DRAW_CW_PANEL && next != DRAW_CW_PANEL) {
            clear_overlay_buffers(CW_PANEL_Y, CW_PANEL_H);
            displayed = DRAW_NONE;
            last_frame = 0;
        }
#endif
        if (previous && !displayed && !swr &&
            next != DRAW_FT8_FULL && next != DRAW_FT8_DOCK)
            custom_mode_restore_stock();

        if (next == DRAW_FT8_FULL || next == DRAW_FT8_DOCK) {
            u16 *const frame = STOCK(0x448b8, frame_fn)(LAYER);
            if (frame) {
                int ready = 1;
#ifdef FT8_STACK_PROBE
                if (next == DRAW_FT8_DOCK && live_view)
                    update_stack_probe();
#endif
#ifdef FT8_LIVE
                u32 revision[4];
#ifdef FT8_RADIO
                if (!live_view)
                    repaint = 1;
                else
#endif
                if (!ft8_live_snapshot(SCREEN_VIEW, revision))
                    ready = 0;
                else
                    for (u32 i = 0; i < 4; ++i)
                        if (revision[i] != live_revision[i]) {
                            live_revision[i] = revision[i];
                            repaint = 1;
                        }
#endif
#ifdef FT8_RX_PROBE
                if (rx_frames - drawn_frames >= 8)
                    repaint = 1;
#endif
                const u32 sentinel_y =
#ifdef FT8_RADIO
                    479;
#else
                    page.y + page.h - 1;
#endif
                if (ready && (repaint || displayed != next || frame != last_frame ||
                              frame[sentinel_y * SCREEN_W] == 0)) {
                    draw_page(frame);
#ifdef FT8_STACK_PROBE
                    if (next == DRAW_FT8_DOCK && live_view)
                        draw_stack_probe(frame);
#endif
                    displayed = next;
                    last_frame = frame;
                    repaint = 0;
                }
            }
        }
#if defined(FT8_CUSTOM_MODES) && !defined(FT8_MODE_PLUGINS)
        else if (next == DRAW_CW_DOCK) {
            u16 *const frame = STOCK(0x448b8, frame_fn)(LAYER);
            if (frame) {
                const int wiped = frame[(CW_DOCK_Y + CW_DOCK_H - 1) * SCREEN_W] == 0;
                if (cw_draw(frame, displayed != DRAW_CW_DOCK || frame != last_frame ||
                            wiped || repaint)) {
                    displayed = DRAW_CW_DOCK;
                    last_frame = frame;
                    repaint = 0;
                }
            }
        }
#endif
#ifdef FT8_MODE_PLUGINS
        else if (next == DRAW_CW_PANEL) {
            u16 *const frame = STOCK(0x448b8, frame_fn)(LAYER);
            if (frame) {
                if (!mode_plugin_draw(frame, SCREEN_W)) {
                    /* Fallback while CW.BIN streams in or fails its checks. */
                    STOCK(0x625a0, fill_fn)(frame, 0x1082, CW_PANEL_Y, CW_PANEL_X,
                                            CW_PANEL_W, CW_PANEL_H);
                    const unsigned state = mode_plugin_status(FT8_LINK_MODE_CW);
                    const char *status = state == MODE_PLUGIN_ERROR ? "CW.BIN MISSING OR INVALID" :
                                         state == MODE_PLUGIN_UNAVAILABLE ? "CW OFFLINE" : "CW LOADING";
                    sized_text(frame, status, CW_TEXT_X, CW_PANEL_Y + 60, 0x1082, 1, 12);
                }
                /* The shell owns the title row so BACK stays reachable while
                   the plugin is loading. */
                STOCK(0x625a0, fill_fn)(frame, 0x1f, CW_BACK_Y, CW_BACK_X, CW_BACK_W, CW_BACK_H);
                sized_text(frame, "BACK", CW_BACK_X + 5, CW_BACK_Y + 4, 0x1f, 1, 12);
                displayed = DRAW_CW_PANEL;
            }
        }
#endif
#ifdef FT8_MODE_PLUGINS
        else if (next == DRAW_SSTV) {
            u16 *const frame = STOCK(0x448b8, frame_fn)(LAYER);
            if (frame) {
                if (!mode_plugin_draw(frame, SCREEN_W) &&
                    mode_plugin_status(FT8_LINK_MODE_SSTV) != MODE_PLUGIN_READY) {
                    STOCK(0xbdd61, void (*)(void *, u32))(frame, SCREEN_W * SCREEN_H * sizeof(u16));
                    const unsigned state = mode_plugin_status(FT8_LINK_MODE_SSTV);
                    const char *status = state == MODE_PLUGIN_ERROR ? "SSTV.BIN MISSING OR INVALID" :
                                         state == MODE_PLUGIN_UNAVAILABLE ? "SSTV OFFLINE" : "SSTV LOADING";
                    text(frame, status, 12, 385, 0x3186, 1);
                }
                ft8_draw_softkey(frame, "BACK", 0, FT8_SOFT_W, FT8_SOFT_BACK_BG, sized_text);
                displayed = DRAW_SSTV;
            }
        }
#endif
    } else {
        /* Stock popups own Layer 5 while visible. Repaint when they dismiss. */
        repaint = 1;
    }
    ((void (*)(void))0x604b0bad)();
}

#ifndef FT8_HOOK_VECTORS
/* Hook entries are branched to by patched stock code with no in-image
   references; this kept table roots them against --gc-sections. */
const void *const ft8_hook_roots[] __attribute__((section(".ft8_hooks"), used)) = {
    (const void *)ft8_touch,     (const void *)ft8_ui_worker,
    (const void *)ft8_pre_swap,  (const void *)ft8_key_send_hook,
#ifdef FT8_RX_PROBE
    (const void *)ft8_audio_probe,
#endif
#ifdef FT8_LIVE
    (const void *)ft8_live_capture,
#endif
};
#endif
