#include "aprs.h"

uint16_t aprs_fcs(const uint8_t *data, size_t size)
{
    uint16_t crc = 0xffffu;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (uint16_t)((crc >> 1) ^ ((crc & 1u) ? 0x8408u : 0u));
    }
    return (uint16_t)~crc;
}

static int digit(char c)
{
    return c >= '0' && c <= '9';
}

static int call_char(char c)
{
    return (c >= 'A' && c <= 'Z') || digit(c);
}

static int split_call(const char *call, unsigned *len, unsigned *ssid)
{
    unsigned n = 0;
    while (n < 6 && call_char(call[n]))
        ++n;
    if (!n)
        return 0;
    *len = n;
    *ssid = 0;
    if (!call[n])
        return 1;
    if (call[n++] != '-' || !digit(call[n]))
        return 0;
    *ssid = (unsigned)(call[n++] - '0');
    if (digit(call[n]))
        *ssid = *ssid * 10u + (unsigned)(call[n++] - '0');
    return *ssid <= 15 && !call[n];
}

int aprs_call_valid(const char *call)
{
    unsigned len, ssid;
    return split_call(call, &len, &ssid);
}

static void pack_address(uint8_t *out, const char *call, unsigned flags)
{
    unsigned len, ssid;
    if (!split_call(call, &len, &ssid))
        return;
    for (unsigned i = 0; i < 6; ++i)
        out[i] = (uint8_t)((i < len ? call[i] : ' ') << 1);
    out[6] = (uint8_t)(0x60u | (ssid << 1) | flags);
}

static int unpack_address(const uint8_t *address, char *out)
{
    unsigned i = 0;
    while (i < 6 && call_char((char)(address[i] >> 1))) {
        if (address[i] & 1u)
            return 0;
        out[i] = (char)(address[i] >> 1);
        ++i;
    }
    if (!i)
        return 0;
    for (unsigned pad = i; pad < 6; ++pad)
        if (address[pad] != (' ' << 1))
            return 0;
    unsigned ssid = (address[6] >> 1) & 15u;
    if (ssid)
        fxp_rt_snprintf(out + i, APRS_CALL_SIZE - i, "-%u", ssid);
    else
        out[i] = '\0';
    return 1;
}

static int coord_valid(const char *p, unsigned deg_digits, const char *hemispheres)
{
    unsigned n = deg_digits + 6;
    if (fxp_rt_strlen(p) != n || p[deg_digits + 2] != '.' ||
        (p[n - 1] != hemispheres[0] && p[n - 1] != hemispheres[1]))
        return 0;
    unsigned degrees = 0, minutes = 0;
    for (unsigned i = 0; i < deg_digits; ++i) {
        if (!digit(p[i]))
            return 0;
        degrees = degrees * 10u + (unsigned)(p[i] - '0');
    }
    for (unsigned i = deg_digits; i < n - 1; ++i) {
        if (i == deg_digits + 2)
            continue;
        if (!digit(p[i]))
            return 0;
        minutes = minutes * 10u + (unsigned)(p[i] - '0');
    }
    unsigned limit = deg_digits == 2 ? 90u : 180u;
    return minutes < 6000u && (degrees < limit || (degrees == limit && !minutes));
}

static size_t compose_info(const struct aprs_draft *d, char *info, size_t capacity,
                           const char **error)
{
    if (d->kind != APRS_POSITION && !d->text[0]) {
        *error = "Enter packet text";
        return 0;
    }
    if (d->kind == APRS_MESSAGE) {
        if (!aprs_call_valid(d->target)) {
            *error = "Enter a valid addressee";
            return 0;
        }
        return (size_t)fxp_rt_snprintf(info, capacity, ":%-9s:%s", d->target, d->text);
    }
    if (d->kind == APRS_POSITION) {
        if (!coord_valid(d->latitude, 2, "NS") || !coord_valid(d->longitude, 3, "EW")) {
            *error = "Use DDMM.mmN and DDDMM.mmE";
            return 0;
        }
        return (size_t)fxp_rt_snprintf(info, capacity, "!%s/%s>%s", d->latitude, d->longitude, d->text);
    }
    return (size_t)fxp_rt_snprintf(info, capacity, ">%s", d->text);
}

size_t aprs_build(const struct aprs_draft *d, uint8_t *frame, const char **error)
{
    *error = NULL;
    if (!aprs_call_valid(d->source) || !fxp_rt_strcmp(d->source, "N0CALL") ||
        !fxp_rt_strncmp(d->source, "N0CALL-", 7)) {
        *error = "Set your station callsign";
        return 0;
    }
    pack_address(frame, "APRS", 0x80u);
    pack_address(frame + 7, d->source, 1);
    frame[14] = 0x03u;
    frame[15] = 0xf0u;
    size_t info_len = compose_info(d, (char *)frame + 16, APRS_MAX_INFO + 1u, error);
    if (!info_len)
        return 0;
    size_t size = 16 + info_len;
    uint16_t fcs = aprs_fcs(frame, size);
    frame[size++] = (uint8_t)fcs;
    frame[size++] = (uint8_t)(fcs >> 8);
    return size;
}

static int compressed_coord(const char *text, uint32_t *value)
{
    *value = 0;
    for (unsigned i = 0; i < 4; ++i) {
        unsigned digit91 = (unsigned)(uint8_t)text[i] - 33u;
        if (digit91 > 90u)
            return 0;
        *value = *value * 91u + digit91;
    }
    return 1;
}

static int position_detail(struct aprs_packet *out, const char *pos)
{
    size_t n = fxp_rt_strlen(pos);
    if (n >= 19 && (pos[7] == 'N' || pos[7] == 'S') &&
        (pos[17] == 'E' || pos[17] == 'W')) {
        fxp_rt_snprintf(out->detail, sizeof(out->detail), "%.8s  %.9s  %s", pos, pos + 9, pos + 19);
        return 1;
    }
    uint32_t y, x;
    if (n < 13 || !compressed_coord(pos + 1, &y) || !compressed_coord(pos + 5, &x))
        return 0;
    float lat = 90.0f - (float)y / 380926.0f;
    float lon = (float)x / 190463.0f - 180.0f;
    unsigned la = (unsigned)(fxp_rt_fabsf(lat) * 10000.0f + 0.5f);
    unsigned lo = (unsigned)(fxp_rt_fabsf(lon) * 10000.0f + 0.5f);
    if (la > 900000 || lo > 1800000)
        return 0;
    fxp_rt_snprintf(out->detail, sizeof(out->detail), "%u.%04u%c  %u.%04u%c  %s",
                    la / 10000, la % 10000, lat < 0 ? 'S' : 'N',
                    lo / 10000, lo % 10000, lon < 0 ? 'W' : 'E', pos + 13);
    return 1;
}

static void describe(struct aprs_packet *out, const char *info)
{
    out->kind = "DATA";
    const char *summary = info;
    const char *pos = NULL;
    switch (info[0]) {
    case '>': out->kind = "STATUS"; summary = info + 1; break;
    case ':':
        if (fxp_rt_strlen(info) > 10 && info[10] == ':') {
            out->kind = "MSG";
            fxp_rt_snprintf(out->detail, sizeof(out->detail), "TO %.9s  %s", info + 1, info + 11);
            return;
        }
        break;
    case '!': case '=':
        pos = info + 1;
        break;
    case '/': case '@':
        if (fxp_rt_strlen(info) > 8)
            pos = info + 8;
        break;
    case '_': out->kind = "WEATHER"; summary = info + 1; break;
    case 'T': if (info[1] == '#') out->kind = "TELEM"; break;
    case ';': case ')': out->kind = "OBJECT"; break;
    case 0x27: case 0x60: out->kind = "MIC-E"; break;
    }
    if (pos && position_detail(out, pos)) {
        out->kind = "POSITION";
        return;
    }
    fxp_rt_strlcpy(out->detail, summary, sizeof(out->detail));
}

int aprs_parse(const uint8_t *frame, size_t size, struct aprs_packet *out)
{
    if (size < 19 || size > APRS_MAX_FRAME ||
        aprs_fcs(frame, size - 2) != (uint16_t)(frame[size - 2] | (frame[size - 1] << 8)))
        return 0;

    char calls[10][APRS_CALL_SIZE];
    unsigned addresses = 0;
    size_t off = 0;
    do {
        if (addresses == 10 || off + 7 + 5 > size ||
            !unpack_address(frame + off, calls[addresses++]))
            return 0;
        off += 7;
    } while (!(frame[off - 1] & 1u));
    if (addresses < 2 || (frame[off] & 0xefu) != 0x03u || frame[off + 1] != 0xf0u)
        return 0;
    off += 2;
    if (size - off - 2 > APRS_MAX_INFO)
        return 0;

    fxp_rt_strlcpy(out->source, calls[1], sizeof(out->source));
    size_t n = (size_t)fxp_rt_snprintf(out->line, sizeof(out->line), "%s>%s", calls[1], calls[0]);
    for (unsigned i = 2; i < addresses; ++i)
        n += (size_t)fxp_rt_snprintf(out->line + n, sizeof(out->line) - n, ",%s%s", calls[i],
                                    (frame[7 * i + 6] & 0x80u) ? "*" : "");
    out->line[n++] = ':';
    char *info = out->line + n;
    while (off < size - 2) {
        uint8_t c = frame[off++];
        out->line[n++] = (c >= 32u && c <= 126u) ? (char)c : '.';
    }
    out->line[n] = '\0';
    describe(out, info);
    return 1;
}
