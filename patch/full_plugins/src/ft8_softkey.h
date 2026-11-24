#ifndef FTX1_FT8_SOFTKEY_H
#define FTX1_FT8_SOFTKEY_H

#include "ft8_ui_layout.h"

enum { FT8_SOFT_BACK_BG = 0x1082 };

typedef void ft8_sized_text_fn(void *, const char *, unsigned, unsigned,
                               unsigned, unsigned, unsigned);

static inline void ft8_draw_softkey(void *frame, const char *label, unsigned x,
                                   unsigned w, unsigned bg, ft8_sized_text_fn *draw_text)
{
    typedef void (*fill_fn)(void *, unsigned, unsigned, unsigned, unsigned, unsigned);
    ((fill_fn)0x604625a0u)(frame, bg, FT8_SOFT_Y, x, w, FT8_SOFT_H);
    draw_text(frame, label, x + w / 2, FT8_SOFT_Y + 22, bg, 0, 16);
}

static inline int ft8_back_softkey_hit(unsigned x, unsigned y)
{
    return x < FT8_SOFT_W && y - FT8_SOFT_Y < FT8_SOFT_H;
}

#endif
