#include "aprs.h"

enum {
    SOFT_W = 133, ROW_Y = 80, ROW_H = 36,
    KBD_X = 30, KBD_Y = 155, KBD_W = 74, KBD_H = 48,
};

static const char *const titles[] = {
    "HF APRS", "HF APRS SETUP", "HF APRS PACKET", "HF APRS COMPOSE",
    "HF APRS KEYBOARD", "HF APRS TX PREVIEW",
};

static const char *const buttons[][6] = {
    [PAGE_MONITOR]  = {"BACK", "OLDER", "SETUP", "NEWER", "CLEAR", "COMPOSE"},
    [PAGE_SETUP]    = {"BACK", NULL, NULL, NULL, NULL, NULL},
    [PAGE_DETAIL]   = {"BACK", NULL, NULL, NULL, NULL, NULL},
    [PAGE_COMPOSE]  = {"BACK", "CALLSIGN", "TYPE", NULL, NULL, "PREVIEW"},
    [PAGE_KEYBOARD] = {"CANCEL", "CLEAR", "DELETE", "SHIFT", "SPACE", "APPLY"},
    [PAGE_PREVIEW]  = {"BACK", NULL, NULL, NULL, NULL, "CONFIRM TX"},
};

static const char *const fields[] = {"CALLSIGN", "ADDRESSEE", "LATITUDE", "LONGITUDE", "PACKET TEXT"};
static const char *const kinds[] = {"STATUS", "MESSAGE", "POSITION"};
static const char keys[][10] = {
    "1234567890",
    "QWERTYUIOP",
    "ASDFGHJKL-",
    "ZXCVBNM.,/",
    "@?!:+=_#()",
};

static void text(const struct aprs_app *s, struct fxp_surface *d, int x, int y,
                 const char *label, uint16_t color)
{
    s->k->gfx.text(d, x, y, label, 14u, color, FXP_COL_BG, FXP_GFX_TRANSPARENT);
}

static void button(const struct aprs_app *s, struct fxp_surface *d, int x, int y,
                   int w, int h, const char *label, uint16_t color)
{
    s->k->gfx.fill_rect(d, x, y, w, h, FXP_COL_PANEL);
    s->k->gfx.rect(d, x, y, w, h, FXP_COL_BORDER);
    int text_w = (int)fxp_rt_strlen(label) * 8;
    text(s, d, x + (w - text_w) / 2, y + (h - 14) / 2, label, color);
}

static void panel(const struct aprs_app *s, struct fxp_surface *d, int y, int h)
{
    s->k->gfx.fill_rect(d, 12, y, 776, h, FXP_COL_PANEL);
    s->k->gfx.rect(d, 12, y, 776, h, FXP_COL_BORDER);
}

static const char *mode_name(uint8_t mode)
{
    switch (mode) {
    case FXP_MODE_USB: return "USB";
    case FXP_MODE_LSB: return "LSB";
    case FXP_MODE_DATA_U: return "DATA-U";
    case FXP_MODE_DATA_L: return "DATA-L";
    default: return "OTHER";
    }
}

static void frequency(char *out, size_t size, uint64_t hz, uint8_t mode)
{
    unsigned f = (unsigned)hz;
    fxp_rt_snprintf(out, size, "%u.%06u MHz  %s", f / 1000000u, f % 1000000u, mode_name(mode));
}

static void text_lines(const struct aprs_app *s, struct fxp_surface *d, int x, int y, const char *value)
{
    while (*value) {
        char line[89];
        size_t n = fxp_rt_strnlen(value, sizeof(line) - 1u);
        fxp_rt_memcpy(line, value, n);
        line[n] = '\0';
        text(s, d, x, y, line, FXP_COL_TEXT);
        value += n;
        y += 23;
    }
}

static unsigned row_index(const struct aprs_app *s, unsigned row)
{
    return (s->next_row + APRS_HISTORY - 1u - (s->scroll + row)) % APRS_HISTORY;
}

static void monitor(const struct aprs_app *s, struct fxp_surface *d)
{
    panel(s, d, 44, 330);
    text(s, d, 24, 54, "UTC", FXP_COL_MUTED);
    text(s, d, 113, 54, "SOURCE", FXP_COL_MUTED);
    text(s, d, 229, 54, "TYPE", FXP_COL_MUTED);
    text(s, d, 325, 54, "DECODED PACKET", FXP_COL_MUTED);
    unsigned visible = s->row_count - s->scroll;
    if (visible > APRS_ROWS)
        visible = APRS_ROWS;
    if (!visible)
        text(s, d, 24, 93, "Waiting for a valid AX.25 APRS packet", FXP_COL_MUTED);
    for (unsigned i = 0; i < visible; ++i) {
        const struct aprs_row *r = &s->rows[row_index(s, i)];
        int y = ROW_Y + (int)i * ROW_H;
        if (i % 2u == 0u)
            s->k->gfx.fill_rect(d, 13, y, 774, ROW_H, FXP_COL_PANEL_ALT);
        text(s, d, 24, y + 10, r->time, FXP_COL_MUTED);
        text(s, d, 113, y + 10, r->packet.source, FXP_COL_ACCENT);
        text(s, d, 229, y + 10, r->packet.kind, FXP_COL_GREEN);
        char clipped[57];
        fxp_rt_strlcpy(clipped, r->packet.detail, sizeof(clipped));
        text(s, d, 325, y + 10, clipped, FXP_COL_TEXT);
    }
    char count[44];
    fxp_rt_snprintf(count, sizeof(count), "Valid packets  %u", s->received);
    text(s, d, 18, 389, count, FXP_COL_MUTED);
    if (s->scroll)
        text(s, d, 300, 389, "Viewing earlier packets", FXP_COL_ACCENT);
}

static void setup(const struct aprs_app *s, struct fxp_surface *d)
{
    text(s, d, 30, 58, "30 METER PRESETS", FXP_COL_ACCENT);
    button(s, d, 30, 80, 350, 48, "10.1476 MHz USB", FXP_COL_ACCENT);
    button(s, d, 400, 80, 350, 48, "10.1510 MHz LSB", FXP_COL_ACCENT);
    text(s, d, 30, 152, "Both presets use 10.1492 / 10.1494 MHz on air.", FXP_COL_TEXT);
    text(s, d, 30, 183, "AFSK 300 baud   /   1600 + 1800 Hz   /   AX.25", FXP_COL_MUTED);
    text(s, d, 30, 223, "Use the main dial for manual tuning.", FXP_COL_TEXT);
    text(s, d, 30, 254, "Listen in USB or LSB with both tones inside the filter.", FXP_COL_TEXT);
    text(s, d, 30, 285, "Send a single packet from COMPOSE.", FXP_COL_TEXT);
}

static void field(const struct aprs_app *s, struct fxp_surface *d, int y,
                  const char *label, const char *value, const char *fallback)
{
    panel(s, d, y, 42);
    text(s, d, 24, y + 13, label, FXP_COL_ACCENT);
    text(s, d, 167, y + 13, value[0] ? value : fallback, value[0] ? FXP_COL_TEXT : FXP_COL_MUTED);
}

static void compose(const struct aprs_app *s, struct fxp_surface *d)
{
    const struct aprs_draft *draft = &s->draft;
    field(s, d, 48, "CALLSIGN", draft->source, "Enter your callsign / SSID");
    field(s, d, 95, "TYPE", kinds[draft->kind], "");
    field(s, d, 142, "TEXT", draft->text, draft->kind == APRS_POSITION ? "Optional comment" : "Tap to enter text");
    if (draft->kind == APRS_MESSAGE)
        field(s, d, 189, "ADDRESSEE", draft->target, "Enter recipient callsign / SSID");
    if (draft->kind == APRS_POSITION) {
        field(s, d, 189, "LATITUDE", draft->latitude, "DDMM.mmN or DDMM.mmS");
        field(s, d, 236, "LONGITUDE", draft->longitude, "DDDMM.mmE or DDDMM.mmW");
    }
}

static void keyboard(const struct aprs_app *s, struct fxp_surface *d)
{
    text(s, d, 30, 58, fields[s->edit_field], FXP_COL_ACCENT);
    panel(s, d, 83, 43);
    text(s, d, 24, 97, s->edit, FXP_COL_TEXT);
    for (unsigned row = 0; row < sizeof(keys) / sizeof(keys[0]); ++row) {
        for (unsigned col = 0; col < sizeof(keys[0]); ++col) {
            char c = keys[row][col];
            if (s->edit_field == EDIT_TEXT && s->caps && c >= 'A' && c <= 'Z')
                c += 'a' - 'A';
            char label[2] = {c, '\0'};
            button(s, d, KBD_X + (int)col * KBD_W, KBD_Y + (int)row * KBD_H,
                   KBD_W - 4, KBD_H - 4, label, FXP_COL_TEXT);
        }
    }
}

static void preview(const struct aprs_app *s, struct fxp_surface *d)
{
    char freq[40];
    frequency(freq, sizeof(freq), s->tx_hz, s->tx_mode);
    text(s, d, 24, 53, "DIAL FREQUENCY", FXP_COL_ACCENT);
    text(s, d, 180, 53, freq, FXP_COL_TEXT);
    panel(s, d, 81, 109);
    text(s, d, 24, 94, s->preview.kind, FXP_COL_ACCENT);
    text_lines(s, d, 24, 128, s->preview.line);
    text(s, d, 24, 219, "300 baud AFSK  /  one APRS packet", FXP_COL_MUTED);
}

static void detail(const struct aprs_app *s, struct fxp_surface *d)
{
    text(s, d, 24, 52, s->detail.time, FXP_COL_MUTED);
    text(s, d, 120, 52, s->detail.packet.source, FXP_COL_ACCENT);
    text(s, d, 236, 52, s->detail.packet.kind, FXP_COL_GREEN);
    panel(s, d, 79, 61);
    text_lines(s, d, 24, 92, s->detail.packet.detail);
    text(s, d, 24, 158, "MONITOR FRAME", FXP_COL_ACCENT);
    panel(s, d, 181, 145);
    text_lines(s, d, 24, 194, s->detail.packet.line);
}

static const char *soft_label(const struct aprs_app *s, unsigned slot)
{
    if (s->tx_state != TX_IDLE)
        return slot == 0 ? (s->tx_state == TX_STOPPING ? NULL : "STOP TX") : NULL;
    if (s->page == PAGE_KEYBOARD && s->edit_field != EDIT_TEXT && (slot == 3 || slot == 4))
        return NULL;
    return buttons[s->page][slot];
}

void aprs_draw(struct aprs_app *s)
{
    struct fxp_fb_buf fb;
    if (s->k->gfx.acquire_back(&fb, 0))
        return;
    struct fxp_surface *d = &fb.surf;
    s->k->gfx.fill_rect(d, 0, 0, FXP_SCREEN_W, FXP_SCREEN_H, FXP_COL_BG);
    s->k->gfx.fill_rect(d, 0, 0, FXP_SCREEN_W, FXP_TOPBAR_H, FXP_COL_TOPBAR);

    char freq[40];
    frequency(freq, sizeof(freq), s->radio.vfo_a_hz, s->radio.mode);
    text(s, d, 12, 11, titles[s->page], FXP_COL_ACCENT);
    int busy = aprs_rx_busy(&s->rx);
    int tx = s->tx_state >= TX_WAIT_PTT;
    text(s, d, 355, 11, tx ? "TX" : busy ? "RX BUSY" : "RX",
         tx ? FXP_COL_RED : busy ? FXP_COL_AMBER : FXP_COL_GREEN);
    text(s, d, 790 - (int)fxp_rt_strlen(freq) * 8, 11, freq, FXP_COL_TEXT);

    switch (s->page) {
    case PAGE_MONITOR: monitor(s, d); break;
    case PAGE_SETUP: setup(s, d); break;
    case PAGE_DETAIL: detail(s, d); break;
    case PAGE_COMPOSE: compose(s, d); break;
    case PAGE_KEYBOARD: keyboard(s, d); break;
    case PAGE_PREVIEW: preview(s, d); break;
    }
    if (s->status && s->page != PAGE_KEYBOARD)
        text(s, d, 18, 411, s->status, FXP_COL_AMBER);
    for (unsigned i = 0; i < 6u; ++i) {
        const char *label = soft_label(s, i);
        if (label)
            button(s, d, (int)i * SOFT_W + 2, FXP_SOFTBAR_Y + 2, SOFT_W - 3, 44,
                   label, s->tx_state != TX_IDLE ? FXP_COL_RED : i == 5u ? FXP_COL_AMBER : FXP_COL_TEXT);
    }
    s->k->gfx.present();
    s->dirty = 0;
    s->draw_ms = s->now;
}

static char *edit_value(struct aprs_app *s, size_t *capacity)
{
    switch (s->edit_field) {
    case EDIT_CALL: *capacity = sizeof(s->draft.source); return s->draft.source;
    case EDIT_TARGET: *capacity = sizeof(s->draft.target); return s->draft.target;
    case EDIT_LAT: *capacity = sizeof(s->draft.latitude); return s->draft.latitude;
    case EDIT_LON: *capacity = sizeof(s->draft.longitude); return s->draft.longitude;
    default: *capacity = sizeof(s->draft.text); return s->draft.text;
    }
}

static void open_keyboard(struct aprs_app *s, uint8_t target)
{
    s->edit_field = target;
    s->caps = 0;
    size_t capacity;
    fxp_rt_strlcpy(s->edit, edit_value(s, &capacity), sizeof(s->edit));
    s->page = PAGE_KEYBOARD;
}

static void append_key(struct aprs_app *s, char c)
{
    size_t capacity;
    edit_value(s, &capacity);
    if (s->edit_field == EDIT_TEXT && s->caps && c >= 'A' && c <= 'Z')
        c += 'a' - 'A';
    size_t n = fxp_rt_strlen(s->edit);
    if (n + 1u < capacity) {
        s->edit[n] = c;
        s->edit[n + 1u] = '\0';
    }
}

void aprs_scroll(struct aprs_app *s, int delta)
{
    int max = s->row_count > APRS_ROWS ? (int)s->row_count - APRS_ROWS : 0;
    int next = (int)s->scroll + delta;
    s->scroll = (unsigned)(next < 0 ? 0 : next > max ? max : next);
    s->dirty = 1;
}

static void cycle_kind(struct aprs_app *s)
{
    s->draft.kind = (s->draft.kind + 1u) % 3u;
    aprs_status(s, NULL);
}

static void softkey(struct aprs_app *s, unsigned slot)
{
    if (!soft_label(s, slot))
        return;
    if (slot == 0) {
        aprs_back(s);
        return;
    }
    switch (s->page) {
    case PAGE_MONITOR:
        if (slot == 1 || slot == 3)
            aprs_scroll(s, slot == 1 ? 4 : -4);
        else if (slot == 2)
            s->page = PAGE_SETUP;
        else if (slot == 4)
            s->row_count = s->scroll = s->received = 0;
        else if (slot == 5)
            s->page = PAGE_COMPOSE;
        break;
    case PAGE_COMPOSE:
        if (slot == 1)
            open_keyboard(s, EDIT_CALL);
        else if (slot == 2)
            cycle_kind(s);
        else if (slot == 5)
            aprs_preview(s);
        break;
    case PAGE_KEYBOARD:
        if (slot == 1) {
            s->edit[0] = '\0';
        } else if (slot == 2) {
            size_t n = fxp_rt_strlen(s->edit);
            if (n)
                s->edit[n - 1u] = '\0';
        } else if (slot == 3) {
            s->caps ^= 1u;
        } else if (slot == 4) {
            append_key(s, ' ');
        } else if (slot == 5) {
            size_t capacity;
            char *value = edit_value(s, &capacity);
            fxp_rt_strlcpy(value, s->edit, capacity);
            aprs_status(s, NULL);
            s->page = PAGE_COMPOSE;
        }
        break;
    case PAGE_PREVIEW:
        if (slot == 5)
            aprs_queue(s);
        break;
    default: break;
    }
}

void aprs_touch(struct aprs_app *s, int x, int y)
{
    if (x < 0 || x >= FXP_SCREEN_W || y < 0 || y >= FXP_SCREEN_H)
        return;
    if (y >= FXP_SOFTBAR_Y) {
        unsigned slot = (unsigned)x / SOFT_W;
        if (slot < 6 && soft_label(s, slot)) {
            s->dirty = 1;
            s->k->input.beep(1);
            softkey(s, slot);
        }
        return;
    }
    if (s->tx_state != TX_IDLE)
        return;
    if (s->page == PAGE_MONITOR && y >= ROW_Y) {
        unsigned row = (unsigned)(y - ROW_Y) / ROW_H;
        if (row < APRS_ROWS && row + s->scroll < s->row_count) {
            s->detail = s->rows[row_index(s, row)];
            s->page = PAGE_DETAIL;
        }
    } else if (s->page == PAGE_SETUP && y >= 80 && y < 128) {
        if (x >= 30 && x < 380)
            aprs_set_preset(s, 0);
        else if (x >= 400 && x < 750)
            aprs_set_preset(s, 1);
    } else if (s->page == PAGE_COMPOSE && x >= 12 && x < 788) {
        if (y >= 48 && y < 90)
            open_keyboard(s, EDIT_CALL);
        else if (y >= 95 && y < 137)
            cycle_kind(s);
        else if (y >= 142 && y < 184)
            open_keyboard(s, EDIT_TEXT);
        else if (y >= 189 && y < 231 && s->draft.kind != APRS_STATUS)
            open_keyboard(s, s->draft.kind == APRS_POSITION ? EDIT_LAT : EDIT_TARGET);
        else if (y >= 236 && y < 278 && s->draft.kind == APRS_POSITION)
            open_keyboard(s, EDIT_LON);
    } else if (s->page == PAGE_KEYBOARD && x >= KBD_X && y >= KBD_Y) {
        unsigned col = (unsigned)(x - KBD_X) / KBD_W;
        unsigned row = (unsigned)(y - KBD_Y) / KBD_H;
        if (col < sizeof(keys[0]) && row < sizeof(keys) / sizeof(keys[0]))
            append_key(s, keys[row][col]);
    }
    s->dirty = 1;
}
