#ifndef FTX1_CW_PLUGIN_UI_H
#define FTX1_CW_PLUGIN_UI_H

/* Shared geometry for the CW decode panel. The resident shell (ft8_menu.c)
   draws the BACK key and the loading fallback with these constants; the
   CW.BIN plugin paints the panel content below the title row. Keeping one
   header prevents the two sides from drifting apart. The panel covers the
   left part of the stock scope band (y 216..419); the spectrum stays
   visible, tunable, to the right. */

enum {
    CW_PANEL_X = 0,
    CW_PANEL_Y = 216,
    CW_PANEL_W = 384,
    CW_PANEL_H = 420 - CW_PANEL_Y,
    CW_BACK_W = 54,
    CW_BACK_H = 22,
    CW_BACK_X = CW_PANEL_X + CW_PANEL_W - CW_BACK_W - 6,
    CW_BACK_Y = CW_PANEL_Y + 4,
    CW_TEXT_X = 8,
    CW_TEXT_Y = CW_PANEL_Y + 32,
    CW_FONT = 22,
    CW_LINE_H = 26,
    /* One glyph occupies CW_FONT pixels; worst-case advance keeps the
       wrap math on the safe side. */
    CW_TEXT_CHARS = (CW_PANEL_W - 2 * CW_TEXT_X) / CW_FONT,
    /* Visible transcript rows, including the time between segments. */
    CW_TEXT_ROWS = 6,
    CW_DIAG_Y = CW_PANEL_Y + CW_PANEL_H - 18,
};

_Static_assert(CW_FONT <= CW_LINE_H, "CW rows must fit their glyph height");
_Static_assert(CW_TEXT_Y + (CW_TEXT_ROWS - 1) * CW_LINE_H + CW_FONT <= CW_PANEL_Y + CW_PANEL_H,
               "CW text must stay inside the panel");

#endif
