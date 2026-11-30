#include "sstv_app.h"

static const uint8_t FONT5X7[][5] = {
    {0x00,0x00,0x00,0x00,0x00}, /* ' ' 0 */
    {0x3E,0x51,0x49,0x45,0x3E}, /* '0' 1 */
    {0x00,0x42,0x7F,0x40,0x00}, /* '1' 2 */
    {0x42,0x61,0x51,0x49,0x46}, /* '2' 3 */
    {0x21,0x41,0x45,0x4B,0x31}, /* '3' 4 */
    {0x18,0x14,0x12,0x7F,0x10}, /* '4' 5 */
    {0x27,0x45,0x45,0x45,0x39}, /* '5' 6 */
    {0x3C,0x4A,0x49,0x49,0x30}, /* '6' 7 */
    {0x01,0x71,0x09,0x05,0x03}, /* '7' 8 */
    {0x36,0x49,0x49,0x49,0x36}, /* '8' 9 */
    {0x06,0x49,0x49,0x29,0x1E}, /* '9' 10 */
    {0x7E,0x11,0x11,0x11,0x7E}, /* 'A' 11 */
    {0x7F,0x49,0x49,0x49,0x36}, /* 'B' 12 */
    {0x3E,0x41,0x41,0x41,0x22}, /* 'C' 13 */
    {0x7F,0x41,0x41,0x22,0x1C}, /* 'D' 14 */
    {0x7F,0x49,0x49,0x49,0x41}, /* 'E' 15 */
    {0x7F,0x09,0x09,0x09,0x01}, /* 'F' 16 */
    {0x3E,0x41,0x49,0x49,0x7A}, /* 'G' 17 */
    {0x7F,0x08,0x08,0x08,0x7F}, /* 'H' 18 */
    {0x00,0x41,0x7F,0x41,0x00}, /* 'I' 19 */
    {0x20,0x40,0x41,0x3F,0x01}, /* 'J' 20 */
    {0x7F,0x08,0x14,0x22,0x41}, /* 'K' 21 */
    {0x7F,0x40,0x40,0x40,0x40}, /* 'L' 22 */
    {0x7F,0x02,0x0C,0x02,0x7F}, /* 'M' 23 */
    {0x7F,0x04,0x08,0x10,0x7F}, /* 'N' 24 */
    {0x3E,0x41,0x41,0x41,0x3E}, /* 'O' 25 */
    {0x7F,0x09,0x09,0x09,0x06}, /* 'P' 26 */
    {0x3E,0x41,0x51,0x21,0x5E}, /* 'Q' 27 */
    {0x7F,0x09,0x19,0x29,0x46}, /* 'R' 28 */
    {0x46,0x49,0x49,0x49,0x31}, /* 'S' 29 */
    {0x01,0x01,0x7F,0x01,0x01}, /* 'T' 30 */
    {0x3F,0x40,0x40,0x40,0x3F}, /* 'U' 31 */
    {0x1F,0x20,0x40,0x20,0x1F}, /* 'V' 32 */
    {0x3F,0x40,0x38,0x40,0x3F}, /* 'W' 33 */
    {0x63,0x14,0x08,0x14,0x63}, /* 'X' 34 */
    {0x07,0x08,0x70,0x08,0x07}, /* 'Y' 35 */
    {0x61,0x51,0x49,0x45,0x43}, /* 'Z' 36 */
    {0x08,0x08,0x08,0x08,0x08}, /* '-' 37 */
    {0x60,0x10,0x08,0x04,0x03}, /* '/' 38 */
    {0x00,0x60,0x60,0x00,0x00}, /* '.' 39 */
    {0x00,0x36,0x36,0x00,0x00}, /* ':' 40 */
    {0x08,0x08,0x3E,0x08,0x08}, /* '+' 41 */
    {0x3E,0x41,0x41,0x3E,0x00}  /* '*' fallback 42 */
};

static uint8_t glyph_col(char c, int col)
{
    int idx = 0;
    if (c >= 'a' && c <= 'z') c = (char)(c - ('a' - 'A'));
    if (c == ' ') idx = 0;
    else if (c >= '0' && c <= '9') idx = 1 + (c - '0');
    else if (c >= 'A' && c <= 'Z') idx = 11 + (c - 'A');
    else if (c == '-') idx = 37;
    else if (c == '/') idx = 38;
    else if (c == '.') idx = 39;
    else if (c == ':') idx = 40;
    else if (c == '+') idx = 41;
    else idx = 42;
    return (col >= 0 && col < 5) ? FONT5X7[idx][col] : 0u;
}

static uint16_t get_le16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void put_le16(uint8_t *dst, uint16_t v) { dst[0] = (uint8_t)v; dst[1] = (uint8_t)(v >> 8); }
static void put_le32(uint8_t *dst, uint32_t v)
{
    dst[0] = (uint8_t)v; dst[1] = (uint8_t)(v >> 8);
    dst[2] = (uint8_t)(v >> 16); dst[3] = (uint8_t)(v >> 24);
}

#define SSTV_DATA_DIR "I:\\FTX-1\\PLUGINS\\DATA\\sstv\\"
#define SSTV_IMAGE_DIR SSTV_DATA_DIR "SSTV"
#define SSTV_CONFIG_PATH SSTV_DATA_DIR "config.bin"

static void image_path(const char *name, char out[SSTV_MAX_PATH])
{
    fxp_rt_snprintf(out, SSTV_MAX_PATH, "%s\\%s", SSTV_IMAGE_DIR, name);
}

void sstv_fill_img_black(uint16_t *img, uint16_t w, uint16_t h)
{
    if (img)
        fxp_rt_memset(img, 0, (size_t)w * h * sizeof(*img));
}

uint16_t *sstv_ensure_img_buf(struct sstv_app *s, int is_tx, uint16_t w, uint16_t h)
{
    const uint32_t px = (uint32_t)w * h;
    if (!px || px > SSTV_LARGE_IMG_PX)
        return NULL;
    uint16_t **other = is_tx ? &s->rx_img : &s->tx_img;
    uint16_t *choices[] = { px <= SSTV_SMALL_IMG_PX ? s->small_img : NULL, s->large_img };
    uint16_t *img = NULL;
    for (unsigned i = 0; i < 2; ++i) {
        if (choices[i] && choices[i] != s->save.img && choices[i] != s->loading_img && choices[i] != *other) {
            img = choices[i];
            break;
        }
    }
    if (!img && *other && *other != s->save.img && *other != s->loading_img &&
        (!is_tx || *other != s->rx_write) && (*other == choices[0] || *other == choices[1])) {
        img = *other;
        *other = NULL;
        if (is_tx) {
            s->rx_write = NULL;
            s->rx_complete = s->rx_partial = 0u;
            s->rx_lines_decoded = 0u;
            s->autosave_pending = 0u;
        }
    }
    if (!img)
        return NULL;

    if (is_tx) {
        s->tx_img = img;
        s->tx_img_w = w;
        s->tx_img_h = h;
    } else {
        s->rx_img = img;
        s->rx_img_w = w;
        s->rx_img_h = h;
    }
    return img;
}

static int is_bmp_name(const char *name)
{
    const size_t n = fxp_rt_strlen(name);
    return n > 4u && n < SSTV_FILE_NAME_CAP &&
           fxp_rt_strcasecmp(name + n - 4u, ".bmp") == 0 &&
           !fxp_rt_strchr(name, '/') && !fxp_rt_strchr(name, '\\') &&
           !fxp_rt_strchr(name, ':');
}

int sstv_bmp_load_tx(struct sstv_app *s, const char *filename)
{
    if (!is_bmp_name(filename))
        return -1;
    char path[SSTV_MAX_PATH];
    image_path(filename, path);
    fxp_file_t *f = K->fs.fopen(path, "rb");
    if (!f)
        return -1;

    uint8_t hdr[54];
    uint16_t *dst = NULL;
    int rc = -1;
    s->loading_bmp = 1u;
    if (K->fs.fread(hdr, sizeof(hdr), f) != sizeof(hdr) || hdr[0] != 'B' || hdr[1] != 'M')
        goto close;
    uint32_t off = get_le32(hdr + 10);
    uint32_t dib = get_le32(hdr + 14);
    int32_t sw = (int32_t)get_le32(hdr + 18);
    int32_t signed_h = (int32_t)get_le32(hdr + 22);
    unsigned bpp = get_le16(hdr + 28);
    if (sw <= 0 || sw > 1600 || !signed_h || signed_h < -1200 || signed_h > 1200 ||
        dib < 40u || off < sizeof(hdr) || dib > off - 14u || off > 65536u ||
        get_le16(hdr + 26) != 1u || get_le32(hdr + 30) != 0u ||
        (bpp != 24u && bpp != 32u))
        goto close;

    unsigned sh = (unsigned)(signed_h > 0 ? signed_h : -signed_h);
    unsigned pixel_bytes = bpp / 8u;
    size_t row_bytes = ((size_t)sw * pixel_bytes + 3u) & ~(size_t)3u;
    if (get_le32(hdr + 2) < off + row_bytes * sh)
        goto close;
    for (uint32_t pos = sizeof(hdr); pos < off; ) {
        size_t n = off - pos;
        if (n > sizeof(s->bmp_row)) n = sizeof(s->bmp_row);
        if (K->fs.fread(s->bmp_row, n, f) != n)
            goto close;
        pos += (uint32_t)n;
    }

    uint8_t mode = (uint8_t)(s->cfg.tx_mode_idx + 1u);
    unsigned w = sstv_mode_width_from_id(mode);
    unsigned h = sstv_mode_height_from_id(mode);
    dst = sstv_ensure_img_buf(s, 1, (uint16_t)w, (uint16_t)h);
    if (!dst)
        goto close;
    s->loading_img = dst;

    unsigned dy = 0;
    for (unsigned sy = 0; sy < sh; ++sy) {
        if (sy % 8u == 0u) {
            K->pump();
            if (K->exit_requested())
                goto close;
            sstv_poll_rx(s);
        }
        if (K->fs.fread(s->bmp_row, row_bytes, f) != row_bytes)
            goto close;
        while (dy < h && (dy * sh) / h == sy) {
            unsigned y = signed_h < 0 ? dy : h - 1u - dy;
            uint16_t *out = dst + (size_t)y * w;
            for (unsigned x = 0; x < w; ++x) {
                const uint8_t *pixel = s->bmp_row + ((x * (unsigned)sw) / w) * pixel_bytes;
                out[x] = FXP_RGB565(pixel[2], pixel[1], pixel[0]);
            }
            ++dy;
        }
    }
    rc = 0;

close:
    if (K->fs.fclose(f) != 0)
        rc = -1;
    s->loading_img = NULL;
    s->loading_bmp = 0u;
    if (rc == 0)
        fxp_rt_strlcpy(s->tx_filename, filename, sizeof(s->tx_filename));
    else if (dst)
        s->tx_img = NULL;
    return rc;
}

static void build_bmp_hdr(uint8_t hdr[54], uint16_t w, uint16_t h, uint32_t img_bytes)
{
    fxp_rt_memset(hdr, 0, 54u);
    hdr[0] = 'B';
    hdr[1] = 'M';
    put_le32(hdr + 2, 54u + img_bytes);
    put_le32(hdr + 10, 54u);
    put_le32(hdr + 14, 40u);
    put_le32(hdr + 18, w);
    put_le32(hdr + 22, h);
    put_le16(hdr + 26, 1u);
    put_le16(hdr + 28, 24u);
    put_le32(hdr + 34, img_bytes);
}

static int write_rx_bmp(struct sstv_app *s)
{
    struct sstv_save_job *job = &s->save;
    char path[SSTV_MAX_PATH];
    char tmp[SSTV_MAX_PATH];
    image_path("SSTV.TMP", tmp);
    fxp_file_t *f = NULL;
    for (unsigned i = 0; i < 9999u; ++i) {
        s->rx_save_seq = (s->rx_save_seq % 9999u) + 1u;
        fxp_rt_snprintf(job->filename, sizeof(job->filename), "RX_%04u.BMP", s->rx_save_seq);
        image_path(job->filename, path);
        f = K->fs.fopen(path, "rb");
        if (!f)
            break;
        K->fs.fclose(f);
    }
    if (f)
        return -1;
    f = K->fs.fopen(tmp, "wb");
    if (!f)
        return -1;

    size_t row_bytes = (job->width * 3u + 3u) & ~(size_t)3u;
    uint8_t hdr[54];
    build_bmp_hdr(hdr, job->width, job->height, (uint32_t)(row_bytes * job->height));
    int ok = K->fs.fwrite(hdr, sizeof(hdr), f) == sizeof(hdr);
    for (unsigned y = job->height; ok && y > 0u; --y) {
        K->gfx.rgb565_to_bgr888(job->img + (size_t)(y - 1u) * job->width, job->row, job->width);
        for (size_t i = job->width * 3u; i < row_bytes; ++i)
            job->row[i] = 0u;
        ok = K->fs.fwrite(job->row, row_bytes, f) == row_bytes;
    }
    if (K->fs.fclose(f) == 0 && ok && K->fs.rename(tmp, path) == 0)
        return 0;
    K->fs.remove(tmp);
    return -1;
}

static void save_worker(void *arg)
{
    struct sstv_app *s = arg;
    int result = write_rx_bmp(s);
    __atomic_store_n(&s->save.result, result, __ATOMIC_RELEASE);
}

int sstv_bmp_save_rx(struct sstv_app *s)
{
    if (s->loading_bmp || s->save_task >= 0 || s->tx_phase != SSTV_TX_IDLE || !s->rx_img ||
        (!s->rx_complete && !s->rx_partial))
        return -1;
    s->save.img = s->rx_img;
    s->save.width = s->rx_img_w;
    s->save.height = s->rx_img_h;
    __atomic_store_n(&s->save.result, 1, __ATOMIC_RELAXED);
    s->save_task = K->rtos.task_create(save_worker, s, s->io_stack, sizeof(s->io_stack),
                                     FXP_PRIO_IO, "sstv-bmp");
    if (s->save_task < 0) {
        s->save.img = NULL;
        return -1;
    }
    s->dirty = 1u;
    return 0;
}

void sstv_bmp_poll_save(struct sstv_app *s, int wait)
{
    if (s->save_task < 0 || (!wait && __atomic_load_n(&s->save.result, __ATOMIC_ACQUIRE) == 1))
        return;
    if (K->rtos.task_join(s->save_task, wait ? FXP_WAIT_FOREVER : 0u) != 0)
        return;
    s->save_task = -1;
    s->save.img = NULL;
    if (__atomic_load_n(&s->save.result, __ATOMIC_ACQUIRE) == 0) {
        fxp_rt_strlcpy(s->rx_saved_name, s->save.filename, sizeof(s->rx_saved_name));
        s->status = "BMP saved";
        if (!wait && s->page == SSTV_FILES)
            sstv_gallery_refresh(s);
    } else {
        s->status = "BMP save failed";
    }
    s->dirty = 1u;
}

struct sstv_config_header {
    uint32_t magic;
    uint16_t schema;
    uint16_t size;
    uint32_t crc;
};

static uint32_t config_crc(const struct sstv_config *cfg)
{
    const uint8_t *p = (const uint8_t *)cfg;
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < sizeof(*cfg); ++i) {
        crc ^= p[i];
        for (unsigned bit = 0; bit < 8u; ++bit)
            crc = (crc >> 1u) ^ ((crc & 1u) ? 0xedb88320u : 0u);
    }
    return ~crc;
}

int sstv_config_read(struct sstv_config *cfg)
{
    fxp_file_t *f = K->fs.fopen(SSTV_CONFIG_PATH, "rb");
    if (!f)
        return -1;
    struct sstv_config_header hdr;
    int ok = K->fs.fread(&hdr, sizeof(hdr), f) == sizeof(hdr) &&
             hdr.magic == 0x46434647u && hdr.schema == SSTV_CFG_SCHEMA_VER &&
             hdr.size == sizeof(*cfg) && K->fs.fread(cfg, sizeof(*cfg), f) == sizeof(*cfg) &&
             hdr.crc == config_crc(cfg) && cfg->magic == SSTV_APP_MAGIC;
    return K->fs.fclose(f) == 0 && ok ? 0 : -1;
}

int sstv_config_write(const struct sstv_config *cfg)
{
    fxp_file_t *f = K->fs.fopen(SSTV_CONFIG_PATH, "wb");
    if (!f)
        return -1;
    const struct sstv_config_header hdr = {0x46434647u, SSTV_CFG_SCHEMA_VER, sizeof(*cfg), config_crc(cfg)};
    int ok = K->fs.fwrite(&hdr, sizeof(hdr), f) == sizeof(hdr) &&
             K->fs.fwrite(cfg, sizeof(*cfg), f) == sizeof(*cfg);
    return K->fs.fclose(f) == 0 && ok ? 0 : -1;
}

int sstv_gen_test_card(struct sstv_app *s, uint8_t style)
{
    uint8_t mode_id = (uint8_t)(s->cfg.tx_mode_idx + 1u);
    uint16_t w = sstv_mode_width_from_id(mode_id);
    uint16_t h = sstv_mode_height_from_id(mode_id);
    uint16_t *dst = sstv_ensure_img_buf(s, 1, w, h);
    if (!dst)
        return -1;

    static const uint16_t bars[8] = {
        FXP_RGB565(220,220,220), FXP_RGB565(220,220,0), FXP_RGB565(0,220,220), FXP_RGB565(0,220,0),
        FXP_RGB565(220,0,220),   FXP_RGB565(220,0,0),   FXP_RGB565(0,0,220),   FXP_RGB565(18,22,30)
    };
    for (uint16_t y = 0u; y < h; ++y) {
        uint16_t *row = dst + (size_t)y * w;
        for (uint16_t x = 0u; x < w; ++x) {
            if (style == CARD_GRAY_RAMP) {
                uint8_t v = (uint8_t)((x * 255u) / (w > 1u ? w - 1u : 1u));
                row[x] = FXP_RGB565(v, v, v);
            } else if (style == CARD_GRID_BARS && ((x % 32u == 0u) || (y % 32u == 0u))) {
                row[x] = FXP_COL_TEXT;
            } else {
                uint32_t b = ((uint32_t)x * 8u) / w;
                row[x] = (y < (h * 3u) / 4u) ? bars[b & 7u]
                                             : (((x / 16u + y / 16u) & 1u) ? FXP_RGB565(36, 52, 74) : FXP_RGB565(18, 26, 38));
            }
        }
    }
    fxp_rt_strlcpy(s->tx_filename, "TEST CARD", sizeof(s->tx_filename));
    return 0;
}

void sstv_overlay_composite_row(const struct sstv_app *s, uint16_t row_idx,
                                uint16_t dst_w, uint16_t dst_h, uint8_t *rgb888_row)
{
    if (!s || !s->cfg.overlay_en || !s->cfg.overlay_text[0] || !rgb888_row || dst_h < 28u)
        return;
    const uint16_t y0 = 6u;
    const uint16_t scale = (dst_w >= 640u) ? 3u : 2u;
    const uint16_t bh = 7u * scale + 6u;
    if (row_idx < y0 || row_idx >= y0 + bh)
        return;

    for (uint16_t x = 0u; x < dst_w; ++x) {
        rgb888_row[x * 3u + 0u] >>= 1;
        rgb888_row[x * 3u + 1u] >>= 1;
        rgb888_row[x * 3u + 2u] >>= 1;
    }
    int gy = (int)(row_idx - (y0 + 3u)) / (int)scale;
    if (gy < 0 || gy >= 7) return;
    int px = 10;
    for (const char *t = s->cfg.overlay_text; *t && px + (int)(6u * scale) < (int)dst_w; ++t) {
        for (int col = 0; col < 5; ++col) {
            if (glyph_col(*t, col) & (1u << gy)) {
                for (uint16_t u = 0u; u < scale; ++u) {
                    int xx = px + col * (int)scale + (int)u;
                    if (xx >= 0 && xx < (int)dst_w) {
                        rgb888_row[xx * 3 + 0] = 255u;
                        rgb888_row[xx * 3 + 1] = 230u;
                        rgb888_row[xx * 3 + 2] = 64u;
                    }
                }
            }
        }
        px += 6 * (int)scale;
    }
}

void sstv_gallery_refresh(struct sstv_app *s)
{
    s->gallery_count = 0u;
    s->gallery_more = 0u;
    fxp_dir_t *d = K->fs.opendir(SSTV_IMAGE_DIR);
    if (!d)
        return;
    struct fxp_dir_entry entry;
    unsigned skipped = 0;
    while (K->fs.readdir(d, &entry) > 0) {
        if (entry.is_dir || !is_bmp_name(entry.name))
            continue;
        if (skipped < s->gallery_offset) {
            ++skipped;
            continue;
        }
        if (s->gallery_count == SSTV_GALLERY_CAP) {
            s->gallery_more = 1u;
            break;
        }
        struct sstv_gallery_entry *item = &s->gallery[s->gallery_count++];
        fxp_rt_strlcpy(item->name, entry.name, sizeof(item->name));
    }
    K->fs.closedir(d);
}
