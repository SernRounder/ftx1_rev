#ifndef FXP_INPUT_H
#define FXP_INPUT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* FTX-1 DISPLAY V01-10 physical key scan codes (0xE0 matrix & direct GPIO). */
enum fxp_key_code {
    FXP_KEY_GM        = 0x0300u,
    FXP_KEY_SDX       = 0x0301u, /* Default stock pass-through: Super-DX / BMP screenshot */
    FXP_KEY_PMG       = 0x0302u,
    FXP_KEY_BAND      = 0x0303u,
    FXP_KEY_MODE      = 0x0304u,
    FXP_KEY_SPLIT     = 0x0305u,
    FXP_KEY_VM        = 0x0306u,
    FXP_KEY_M2V       = 0x0307u,
    FXP_KEY_QMB       = 0x0308u,
    FXP_KEY_CLAR      = 0x0309u,
    FXP_KEY_BACK      = 0x030Au,
    FXP_KEY_FAST      = 0x030Bu,
    FXP_KEY_DISP      = 0x030Cu,
    FXP_KEY_PWR_LOCK  = 0x031Fu, /* Safety pass-through: never suppressed */
    FXP_KEY_SUB_DIAL  = 0x0320u,
    FXP_KEY_SUB_DSP   = 0x0321u,
    FXP_KEY_FUNC      = 0x0322u,
    FXP_KEY_MAIN_DSP  = 0x0323u,
};

enum fxp_key_action {
    FXP_KEY_RELEASE    = 0,
    FXP_KEY_PRESS      = 1,
    FXP_KEY_LONG_PRESS = 2,
};

enum fxp_dial_id {
    FXP_DIAL_MAIN = 0,
    FXP_DIAL_FUNC = 1,
    FXP_DIAL_SUB  = 2,
    FXP_DIAL_VOL  = 3,
    FXP_DIAL_SQL  = 4,
    FXP_DIAL_COUNT = 5,
};

enum fxp_dial_route_mode {
    FXP_DIAL_ROUTE_HOST_FOCUS = 0, /* Host moves widget focus / adjusts locked control */
    FXP_DIAL_ROUTE_RADIO_HUD  = 1, /* Forward to MAIN & draw non-blocking FXP TopBar HUD */
    FXP_DIAL_ROUTE_PLUGIN     = 2, /* Intercept & deliver FXP_EV_DIAL to plugin */
};

enum fxp_touch_action {
    FXP_TOUCH_UP   = 0,
    FXP_TOUCH_DOWN = 1,
    FXP_TOUCH_MOVE = 2,
};

#ifdef __cplusplus
}
#endif

#endif /* FXP_INPUT_H */
