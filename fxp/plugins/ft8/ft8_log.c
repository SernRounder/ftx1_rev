#include "ft8_app.h"

struct ft8_cfg_blob {
    uint32_t          magic;
    uint16_t          schema_ver;
    uint16_t          payload_sz;
    uint32_t          crc32;
    struct ft8_config cfg;
};

static uint32_t crc32_calc(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0u; i < len; ++i) {
        c ^= p[i];
        for (int b = 0; b < 8; ++b)
            c = (c & 1u) ? ((c >> 1) ^ 0xEDB88320u) : (c >> 1);
    }
    return ~c;
}

static void upper_trim(char *dst, const char *src, size_t cap)
{
    size_t j = 0u;
    if (!dst || !cap)
        return;
    if (src) {
        while (*src == ' ')
            src++;
        while (*src && *src != ' ' && *src != '\r' && *src != '\n' && j + 1u < cap) {
            char c = *src++;
            if (c >= 'a' && c <= 'z')
                c = (char)(c - ('a' - 'A'));
            dst[j++] = c;
        }
    }
    dst[j] = '\0';
}

static uint8_t band_id_from_hz(uint64_t hz)
{
    if (hz >= 1800000ull && hz <= 2000000ull) return 1u;
    if (hz >= 3500000ull && hz <= 4000000ull) return 2u;
    if (hz >= 7000000ull && hz <= 7300000ull) return 3u;
    if (hz >= 10100000ull && hz <= 10150000ull) return 4u;
    if (hz >= 14000000ull && hz <= 14350000ull) return 5u;
    if (hz >= 18068000ull && hz <= 18168000ull) return 6u;
    if (hz >= 21000000ull && hz <= 21450000ull) return 7u;
    if (hz >= 24890000ull && hz <= 24990000ull) return 8u;
    if (hz >= 28000000ull && hz <= 29700000ull) return 9u;
    if (hz >= 50000000ull && hz <= 54000000ull) return 10u;
    return 0u;
}

static uint8_t band_id_from_name(const char *s)
{
    char u[12];
    upper_trim(u, s, sizeof(u));
    if (fxp_rt_strcmp(u, "160M") == 0) return 1u;
    if (fxp_rt_strcmp(u, "80M") == 0)  return 2u;
    if (fxp_rt_strcmp(u, "40M") == 0)  return 3u;
    if (fxp_rt_strcmp(u, "30M") == 0)  return 4u;
    if (fxp_rt_strcmp(u, "20M") == 0)  return 5u;
    if (fxp_rt_strcmp(u, "17M") == 0)  return 6u;
    if (fxp_rt_strcmp(u, "15M") == 0)  return 7u;
    if (fxp_rt_strcmp(u, "12M") == 0)  return 8u;
    if (fxp_rt_strcmp(u, "10M") == 0)  return 9u;
    if (fxp_rt_strcmp(u, "6M") == 0)   return 10u;
    return 0u;
}

static uint64_t approx_hz_from_band_id(uint8_t bid)
{
    static const uint64_t f[11] = {
        0ull, 1840000ull, 3573000ull, 7074000ull, 10136000ull, 14074000ull,
        18100000ull, 21074000ull, 24915000ull, 28074000ull, 50313000ull
    };
    return (bid <= 10u) ? f[bid] : 0ull;
}

static const char *band_adif_name(uint8_t bid)
{
    static const char *const nm[11] = {
        "20M", "160M", "80M", "40M", "30M", "20M", "17M", "15M", "12M", "10M", "6M"
    };
    return (bid <= 10u) ? nm[bid] : "20M";
}

int ft8_cfg_load(struct ft8_config *cfg)
{
    if (!K || !cfg)
        return -1;
    fxp_file_t *f = K->fs.fopen(FT8_CFG_PATH, "rb");
    if (!f)
        return -1;
    struct ft8_cfg_blob blob;
    size_t got = K->fs.fread(&blob, sizeof(blob), f);
    K->fs.fclose(f);
    if (got != sizeof(blob))
        return -1;
    if (blob.magic != FT8_APP_MAGIC || blob.schema_ver != FT8_CFG_SCHEMA_VER ||
        blob.payload_sz != sizeof(struct ft8_config))
        return -1;
    if (crc32_calc(&blob.cfg, sizeof(blob.cfg)) != blob.crc32)
        return -1;
    *cfg = blob.cfg;
    return 0;
}

int ft8_cfg_save(const struct ft8_config *cfg)
{
    if (!K || !cfg)
        return -1;
    K->fs.mkdir("I:\\FTX-1\\PLUGINS");
    K->fs.mkdir("I:\\FTX-1\\PLUGINS\\DATA");
    K->fs.mkdir(FT8_CFG_DIR);

    struct ft8_cfg_blob blob;
    blob.magic = FT8_APP_MAGIC;
    blob.schema_ver = FT8_CFG_SCHEMA_VER;
    blob.payload_sz = sizeof(struct ft8_config);
    blob.crc32 = crc32_calc(cfg, sizeof(*cfg));
    blob.cfg = *cfg;

    fxp_file_t *f = K->fs.fopen(FT8_CFG_TMP_PATH, "wb");
    if (!f)
        return -1;
    size_t wr = K->fs.fwrite(&blob, sizeof(blob), f);
    K->fs.fclose(f);
    if (wr != sizeof(blob))
        return -1;
    K->fs.remove(FT8_CFG_PATH);
    return K->fs.rename(FT8_CFG_TMP_PATH, FT8_CFG_PATH);
}

static void add_worked_entry(const char *call, uint8_t bid, enum ft8_mode mode)
{
    if (!S || !call || !call[0])
        return;
    struct ft8_worked_entry *entries = S->worked[mode];
    uint16_t count = S->worked_count[mode];
    for (uint16_t i = 0u; i < count; ++i) {
        if (entries[i].band_id == bid && fxp_rt_strcmp(entries[i].call, call) == 0)
            return;
    }
    if (count < FT8_WORKED_CAP) {
        fxp_rt_strlcpy(entries[count].call, call, sizeof(entries[count].call));
        entries[count].band_id = bid;
        ++S->worked_count[mode];
    }
}

static void push_recent_qso(const struct fxp_qso_record *rec)
{
    if (!S || !rec || !rec->callsign[0])
        return;
    uint8_t n = S->recent_count;
    if (n >= FT8_RECENT_QSOS)
        n = FT8_RECENT_QSOS - 1u;
    for (int i = (int)n; i > 0; --i)
        S->recent_qsos[i] = S->recent_qsos[i - 1];
    S->recent_qsos[0] = *rec;
    if (S->recent_count < FT8_RECENT_QSOS)
        S->recent_count++;
}

static uint64_t parse_mhz_to_hz(const char *s)
{
    uint64_t ip = 0ull, fp = 0ull, div = 1ull;
    int dot = 0;
    while (*s) {
        char c = *s++;
        if (c == '.') { dot = 1; continue; }
        if (c < '0' || c > '9') break;
        if (!dot) {
            ip = ip * 10ull + (uint64_t)(c - '0');
        } else if (div < 1000000ull) {
            fp = fp * 10ull + (uint64_t)(c - '0');
            div *= 10ull;
        }
    }
    return ip * 1000000ull + (fp * 1000000ull) / div;
}

void ft8_log_refresh_recent(void)
{
    if (!K || !S)
        return;

    fxp_rt_memset(S->worked_count, 0, sizeof(S->worked_count));
    S->recent_count = 0u;
    S->total_logged = 0u;

    struct fxp_file_stat st;
    if (K->fs.stat(FT8_LOG_PATH, &st) != 0 || !st.exists || st.size == 0u)
        return;

    fxp_file_t *f = K->fs.fopen(FT8_LOG_PATH, "rb");
    if (!f)
        return;

    /* Streaming ADIF parser keeping tiny stack footprint */
    enum { P_TEXT = 0, P_TAG_NAME, P_TAG_LEN, P_TAG_TYPE, P_TAG_VAL } state = P_TEXT;
    char tag[20], val[48];
    uint8_t tag_len = 0u;
    int32_t val_rem = 0;
    uint8_t val_wr = 0u;

    struct fxp_qso_record cur;
    fxp_rt_memset(&cur, 0, sizeof(cur));
    uint8_t cur_bid = 0u;
    int ft4_submode = 0;

    uint8_t buf[256];
    for (;;) {
        size_t got = K->fs.fread(buf, sizeof(buf), f);
        if (got == 0u)
            break;
        for (size_t i = 0u; i < got; ++i) {
            char ch = (char)buf[i];
            if (state == P_TAG_VAL) {
                if (val_wr + 1u < sizeof(val))
                    val[val_wr++] = ch;
                if (--val_rem > 0)
                    continue;
                val[val_wr] = '\0';
                if (fxp_rt_strcasecmp(tag, "CALL") == 0) {
                    upper_trim(cur.callsign, val, sizeof(cur.callsign));
                } else if (fxp_rt_strcasecmp(tag, "GRIDSQUARE") == 0) {
                    upper_trim(cur.grid, val, sizeof(cur.grid));
                } else if (fxp_rt_strcasecmp(tag, "MY_GRIDSQUARE") == 0) {
                    upper_trim(cur.my_grid, val, sizeof(cur.my_grid));
                } else if (fxp_rt_strcasecmp(tag, "BAND") == 0) {
                    cur_bid = band_id_from_name(val);
                    if (cur.freq_hz == 0ull)
                        cur.freq_hz = approx_hz_from_band_id(cur_bid);
                } else if (fxp_rt_strcasecmp(tag, "FREQ") == 0) {
                    uint64_t fhz = parse_mhz_to_hz(val);
                    if (fhz > 0ull) {
                        cur.freq_hz = fhz;
                        cur_bid = band_id_from_hz(fhz);
                    }
                } else if (fxp_rt_strcasecmp(tag, "MODE") == 0) {
                    upper_trim(cur.mode, val, sizeof(cur.mode));
                } else if (fxp_rt_strcasecmp(tag, "SUBMODE") == 0) {
                    ft4_submode = fxp_rt_strcasecmp(val, "FT4") == 0;
                } else if (fxp_rt_strcasecmp(tag, "RST_SENT") == 0) {
                    upper_trim(cur.rst_sent, val, sizeof(cur.rst_sent));
                } else if (fxp_rt_strcasecmp(tag, "RST_RCVD") == 0) {
                    upper_trim(cur.rst_rcvd, val, sizeof(cur.rst_rcvd));
                }
                state = P_TEXT;
                continue;
            }

            if (state == P_TEXT) {
                if (ch == '<') {
                    tag_len = 0u;
                    val_rem = 0;
                    state = P_TAG_NAME;
                }
            } else if (state == P_TAG_NAME) {
                if (ch == ':') {
                    tag[tag_len] = '\0';
                    state = P_TAG_LEN;
                } else if (ch == '>') {
                    tag[tag_len] = '\0';
                    if (fxp_rt_strcasecmp(tag, "EOR") == 0) {
                        if (cur.callsign[0]) {
                            cur.band_id = cur_bid ? cur_bid : band_id_from_hz(cur.freq_hz);
                            if (cur.freq_hz == 0ull)
                                cur.freq_hz = approx_hz_from_band_id(cur.band_id);
                            if (ft4_submode || fxp_rt_strcmp(cur.mode, "FT4") == 0) {
                                fxp_rt_strlcpy(cur.mode, "FT4", sizeof(cur.mode));
                                add_worked_entry(cur.callsign, cur.band_id, MODE_FT4);
                            } else if (!cur.mode[0] || fxp_rt_strcmp(cur.mode, "FT8") == 0) {
                                add_worked_entry(cur.callsign, cur.band_id, MODE_FT8);
                            }
                            push_recent_qso(&cur);
                            S->total_logged++;
                        }
                        fxp_rt_memset(&cur, 0, sizeof(cur));
                        cur_bid = 0u;
                        ft4_submode = 0;
                    }
                    state = P_TEXT;
                } else if (tag_len + 1u < sizeof(tag)) {
                    tag[tag_len++] = ch;
                }
            } else if (state == P_TAG_LEN) {
                if (ch >= '0' && ch <= '9') {
                    val_rem = val_rem * 10 + (ch - '0');
                } else if (ch == ':') {
                    state = P_TAG_TYPE;
                } else if (ch == '>') {
                    val_wr = 0u;
                    state = (val_rem > 0) ? P_TAG_VAL : P_TEXT;
                } else {
                    state = P_TEXT;
                }
            } else if (state == P_TAG_TYPE) {
                if (ch == '>') {
                    val_wr = 0u;
                    state = (val_rem > 0) ? P_TAG_VAL : P_TEXT;
                }
            }
        }
    }
    K->fs.fclose(f);
}

int ft8_log_is_worked(const char *call, uint64_t freq_hz)
{
    char norm[14];
    if (!S || S->mode == MODE_JS8 || !call || !call[0])
        return 0;
    upper_trim(norm, call, sizeof(norm));
    if (!norm[0] || fxp_rt_strcmp(norm, "CQ") == 0 || fxp_rt_strcmp(norm, "DE") == 0)
        return 0;
    uint8_t bid = band_id_from_hz(freq_hz);
    const struct ft8_worked_entry *entries = S->worked[S->mode];
    for (uint16_t i = 0u; i < S->worked_count[S->mode]; ++i) {
        if (fxp_rt_strcmp(entries[i].call, norm) == 0 &&
            (bid == 0u || entries[i].band_id == 0u || entries[i].band_id == bid))
            return 1;
    }
    return 0;
}

void ft8_log_record_qso(const char *call, const char *grid, uint64_t freq_hz,
                        const char *rst_s, const char *rst_r, uint16_t pwr_dw, const char *my_grid)
{
    struct fxp_qso_record rec;
    struct fxp_time_sync ts;
    struct fxp_datetime dt;
    if (!K || !S || S->mode == MODE_JS8 || !call || !call[0])
        return;

    fxp_rt_memset(&rec, 0, sizeof(rec));
    fxp_rt_memset(&ts, 0, sizeof(ts));
    fxp_rt_memset(&dt, 0, sizeof(dt));
    K->time.get_utc_sync(&ts);
    fxp_utc_us_to_datetime(&ts, &dt);

    upper_trim(rec.callsign, call, sizeof(rec.callsign));
    if (!rec.callsign[0])
        return;
    upper_trim(rec.grid, grid, sizeof(rec.grid));
    upper_trim(rec.my_grid, my_grid, sizeof(rec.my_grid));
    fxp_rt_strlcpy(rec.mode, ft8_modes[S->mode].name, sizeof(rec.mode));
    fxp_rt_strlcpy(rec.rst_sent, (rst_s && rst_s[0]) ? rst_s : "-10", sizeof(rec.rst_sent));
    fxp_rt_strlcpy(rec.rst_rcvd, (rst_r && rst_r[0]) ? rst_r : "-10", sizeof(rec.rst_rcvd));
    rec.freq_hz = freq_hz;
    rec.band_id = band_id_from_hz(freq_hz);
    rec.utc_unix_s = (uint32_t)(ts.utc_us / 1000000ull);
    rec.tx_power_dw = pwr_dw;

    K->fs.mkdir(FT8_LOG_DIR);
    struct fxp_file_stat st;
    int need_hdr = (K->fs.stat(FT8_LOG_PATH, &st) != 0 || !st.exists || st.size == 0u);

    fxp_file_t *f = K->fs.fopen(FT8_LOG_PATH, "ab");
    if (!f)
        return;
    if (need_hdr) {
        static const char hdr[] = "<ADIF_VER:5>3.1.4 <EOH>\n";
        K->fs.fwrite(hdr, sizeof(hdr) - 1u, f);
    }

    char line[240];
    const char *bname = band_adif_name(rec.band_id);
    uint32_t mhz = (uint32_t)(freq_hz / 1000000ull);
    uint32_t hz_frac = (uint32_t)(freq_hz % 1000000ull);
    char fstr[16];
    if (hz_frac % 1000u != 0u)
        fxp_rt_snprintf(fstr, sizeof(fstr), "%u.%06u", (unsigned)mhz, (unsigned)hz_frac);
    else
        fxp_rt_snprintf(fstr, sizeof(fstr), "%u.%03u", (unsigned)mhz, (unsigned)(hz_frac / 1000u));

    int n = fxp_rt_snprintf(
        line, sizeof(line),
        "<CALL:%u>%s <QSO_DATE:8>%04u%02u%02u <TIME_ON:6>%02u%02u%02u "
        "<BAND:%u>%s <FREQ:%u>%s %s <RST_SENT:%u>%s <RST_RCVD:%u>%s",
        (unsigned)fxp_rt_strlen(rec.callsign), rec.callsign,
        (unsigned)dt.year, (unsigned)dt.month, (unsigned)dt.day,
        (unsigned)dt.hour, (unsigned)dt.min, (unsigned)dt.sec,
        (unsigned)fxp_rt_strlen(bname), bname,
        (unsigned)fxp_rt_strlen(fstr), fstr,
        S->mode == MODE_FT4 ? "<MODE:4>MFSK <SUBMODE:3>FT4" : "<MODE:3>FT8",
        (unsigned)fxp_rt_strlen(rec.rst_sent), rec.rst_sent,
        (unsigned)fxp_rt_strlen(rec.rst_rcvd), rec.rst_rcvd);
    if (n > 0 && (size_t)n < sizeof(line) && rec.grid[0]) {
        int m = fxp_rt_snprintf(line + n, sizeof(line) - (size_t)n,
                                " <GRIDSQUARE:%u>%s", (unsigned)fxp_rt_strlen(rec.grid), rec.grid);
        if (m > 0) n += m;
    }
    if (n > 0 && (size_t)n < sizeof(line)) {
        int m = fxp_rt_snprintf(line + n, sizeof(line) - (size_t)n, " <EOR>\n");
        if (m > 0) n += m;
    }
    if (n > 0)
        K->fs.fwrite(line, (size_t)n, f);
    K->fs.fclose(f);

    add_worked_entry(rec.callsign, rec.band_id, S->mode);
    push_recent_qso(&rec);
    S->total_logged++;
    fxp_rt_strlcpy(S->last_logged_call, rec.callsign, sizeof(S->last_logged_call));
}
