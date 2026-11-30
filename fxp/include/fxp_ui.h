#ifndef FXP_UI_H
#define FXP_UI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FXP_UI_MAGIC   0x32495546u /* "FUI2" */
#define FXP_UI_VERSION 2u

enum {
    FXP_UI_MAX_PAGES   = 16,
    FXP_UI_MAX_WIDGETS = 128,
    FXP_UI_MAX_STATES  = 128,
};

enum fxp_widget_type {
    FXP_W_PANEL      = 1,
    FXP_W_ROW        = 2,
    FXP_W_COL        = 3,
    FXP_W_LABEL      = 4,
    FXP_W_METRIC     = 5,
    FXP_W_BUTTON     = 6,
    FXP_W_TOGGLE     = 7,
    FXP_W_SELECT     = 8,
    FXP_W_STEPPER    = 9,
    FXP_W_TEXT_INPUT = 10,
    FXP_W_PROGRESS   = 11,
    FXP_W_METER      = 12,
    FXP_W_LIST       = 13,
    FXP_W_CANVAS     = 14,
};

enum fxp_widget_style {
    FXP_STYLE_DEFAULT = 0,
    FXP_STYLE_PRIMARY = 1,
    FXP_STYLE_DANGER  = 2,
    FXP_STYLE_AMBER   = 3,
    FXP_STYLE_MUTED   = 4,
    FXP_STYLE_CARD    = 5,
};

enum fxp_page_flags {
    FXP_PAGE_FLAG_NONE         = 0,
    FXP_PAGE_FLAG_HIDE_TOPBAR  = 1u << 0,
    FXP_PAGE_FLAG_HIDE_SOFTBAR = 1u << 1,
};

/* Binary schema v2 layout inside .fxp_ui section:
 *   [fxp_ui_bin_header] (16 B)
 *   [fxp_ui_page_def    x page_count]    (40 B each)
 *   [fxp_ui_softkey_def x softkey_count] (24 B each)
 *   [fxp_ui_widget_def  x widget_count]  (104 B each)
 */
struct fxp_ui_bin_header {
    uint32_t magic;         /* FXP_UI_MAGIC ("FUI2") */
    uint16_t version;       /* FXP_UI_VERSION (2) */
    uint16_t root_page_id;
    uint16_t page_count;
    uint16_t softkey_count;
    uint16_t widget_count;
    uint16_t reserved;
};
_Static_assert(sizeof(struct fxp_ui_bin_header) == 16, "fxp_ui_bin_header size");

struct fxp_ui_page_def {
    uint16_t page_id;
    uint16_t flags;
    uint16_t bg_rgb565;
    uint16_t default_focus_id;
    char     title[32];
};
_Static_assert(sizeof(struct fxp_ui_page_def) == 40, "fxp_ui_page_def size");

struct fxp_ui_softkey_def {
    uint16_t page_id;
    uint8_t  slot;     /* 0..5 bottom softkeys */
    uint8_t  style;    /* enum fxp_widget_style */
    uint16_t event_id;
    uint16_t state_id; /* Optional boolean state for active highlight */
    char     label[16];
};
_Static_assert(sizeof(struct fxp_ui_softkey_def) == 24, "fxp_ui_softkey_def size");

struct fxp_ui_widget_def {
    uint16_t widget_id;
    uint16_t page_id;
    uint16_t parent_id; /* 0 = root page body, else parent container */
    uint8_t  type;      /* enum fxp_widget_type */
    uint8_t  style;     /* enum fxp_widget_style */
    int16_t  x;
    int16_t  y;
    uint16_t w;
    uint16_t h;
    uint16_t state_id;
    uint16_t event_id;
    int32_t  min_val;
    int32_t  max_val;
    int32_t  step_val;
    uint16_t fg_rgb565;
    uint16_t bg_rgb565;
    char     label[32];
    char     aux[36];
};
_Static_assert(sizeof(struct fxp_ui_widget_def) == 104, "fxp_ui_widget_def size");

/* C99 Macro DSL for compiling identical binary UI schemas v2 directly inside C plugins. */
#define FXP_UI_SECTION __attribute__((section(".fxp_ui"), aligned(4), used))

#define FXP_DEFINE_UI_SCHEMA(sym, root_page, n_pages, n_softkeys, n_widgets) \
    struct sym##_schema_blob {                                               \
        struct fxp_ui_bin_header hdr;                                        \
        struct fxp_ui_page_def pages[n_pages];                               \
        struct fxp_ui_softkey_def softkeys[n_softkeys];                      \
        struct fxp_ui_widget_def widgets[n_widgets];                         \
    };                                                                       \
    FXP_UI_SECTION const struct sym##_schema_blob sym =

#define FXP_UI_HEADER(root_page, n_pages, n_softkeys, n_widgets) \
    { FXP_UI_MAGIC, FXP_UI_VERSION, (root_page), (n_pages), (n_softkeys), (n_widgets), 0 }

#define FXP_PAGE(id_, flags_, bg_, focus_id_, title_) \
    { (id_), (flags_), (bg_), (focus_id_), (title_) }

#define FXP_SOFTKEY(page_, slot_, style_, ev_, st_, label_) \
    { (page_), (slot_), (style_), (ev_), (st_), (label_) }

#define FXP_WIDGET(id_, page_, parent_, type_, style_, x_, y_, w_, h_, st_, ev_, mn_, mx_, step_, fg_, bg_, lbl_, aux_) \
    { (id_), (page_), (parent_), (type_), (style_), (x_), (y_), (w_), (h_), \
      (st_), (ev_), (mn_), (mx_), (step_), (fg_), (bg_), (lbl_), (aux_) }

#define FXP_PANEL(id_, page_, parent_, x_, y_, w_, h_, bg_, title_) \
    FXP_WIDGET(id_, page_, parent_, FXP_W_PANEL, FXP_STYLE_CARD, x_, y_, w_, h_, 0, 0, 0, 0, 0, 0, bg_, title_, "")

#define FXP_LABEL(id_, page_, parent_, x_, y_, w_, h_, st_, fg_, label_, fmt_) \
    FXP_WIDGET(id_, page_, parent_, FXP_W_LABEL, FXP_STYLE_DEFAULT, x_, y_, w_, h_, st_, 0, 0, 0, 0, fg_, 0, label_, fmt_)

#define FXP_METRIC(id_, page_, parent_, x_, y_, w_, h_, st_, fg_, bg_, label_, unit_) \
    FXP_WIDGET(id_, page_, parent_, FXP_W_METRIC, FXP_STYLE_CARD, x_, y_, w_, h_, st_, 0, 0, 0, 0, fg_, bg_, label_, unit_)

#define FXP_BUTTON(id_, page_, parent_, style_, x_, y_, w_, h_, ev_, label_) \
    FXP_WIDGET(id_, page_, parent_, FXP_W_BUTTON, style_, x_, y_, w_, h_, 0, ev_, 0, 0, 0, 0, 0, label_, "")

#define FXP_TOGGLE(id_, page_, parent_, style_, x_, y_, w_, h_, st_, ev_, label_) \
    FXP_WIDGET(id_, page_, parent_, FXP_W_TOGGLE, style_, x_, y_, w_, h_, st_, ev_, 0, 1, 1, 0, 0, label_, "")

#define FXP_SELECT(id_, page_, parent_, x_, y_, w_, h_, st_, ev_, count_, label_, opts_) \
    FXP_WIDGET(id_, page_, parent_, FXP_W_SELECT, FXP_STYLE_DEFAULT, x_, y_, w_, h_, st_, ev_, 0, (count_) - 1, 1, 0, 0, label_, opts_)

#define FXP_STEPPER(id_, page_, parent_, x_, y_, w_, h_, st_, ev_, mn_, mx_, step_, label_, unit_) \
    FXP_WIDGET(id_, page_, parent_, FXP_W_STEPPER, FXP_STYLE_DEFAULT, x_, y_, w_, h_, st_, ev_, mn_, mx_, step_, 0, 0, label_, unit_)

#define FXP_TEXT_INPUT(id_, page_, parent_, x_, y_, w_, h_, st_, ev_, maxlen_, kbmode_, label_, hint_) \
    FXP_WIDGET(id_, page_, parent_, FXP_W_TEXT_INPUT, FXP_STYLE_DEFAULT, x_, y_, w_, h_, st_, ev_, 0, maxlen_, kbmode_, 0, 0, label_, hint_)

#define FXP_PROGRESS(id_, page_, parent_, x_, y_, w_, h_, st_, mx_, fg_, label_) \
    FXP_WIDGET(id_, page_, parent_, FXP_W_PROGRESS, FXP_STYLE_DEFAULT, x_, y_, w_, h_, st_, 0, 0, mx_, 0, fg_, 0, label_, "")

#define FXP_METER(id_, page_, parent_, x_, y_, w_, h_, st_, mx_, fg_, label_) \
    FXP_WIDGET(id_, page_, parent_, FXP_W_METER, FXP_STYLE_DEFAULT, x_, y_, w_, h_, st_, 0, 0, mx_, 0, fg_, 0, label_, "")

#define FXP_LIST(id_, page_, parent_, x_, y_, w_, h_, ev_, cols_, label_) \
    FXP_WIDGET(id_, page_, parent_, FXP_W_LIST, FXP_STYLE_DEFAULT, x_, y_, w_, h_, 0, ev_, 0, 0, cols_, 0, 0, label_, "")

#define FXP_CANVAS(id_, page_, parent_, x_, y_, w_, h_, ev_, label_) \
    FXP_WIDGET(id_, page_, parent_, FXP_W_CANVAS, FXP_STYLE_DEFAULT, x_, y_, w_, h_, 0, ev_, 0, 0, 0, 0, 0, label_, "")

#ifdef __cplusplus
}
#endif

#endif /* FXP_UI_H */
