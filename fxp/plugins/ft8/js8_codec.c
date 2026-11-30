#include "js8_codec.h"
#include "js8_ldpc_tables.h"

enum { JS8_BITS = 174, JS8_INFO_BITS = 87, JS8_PAYLOAD_BITS = 72 };

static const uint8_t costas[] = { 4, 2, 5, 6, 1, 3, 0 };
static const char alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ /@";

/* Normal text frames use a two-bit data/encoding tag and a 0 then 1s as
   padding. These are the protocol's legacy Huffman codewords. */
static const struct { char ch; uint8_t bits, len; } huffman[] = {
    { ' ', 1, 2 }, { 'E', 4, 3 }, { 'T', 13, 4 }, { 'A', 3, 4 },
    { 'O', 31, 5 }, { 'I', 28, 5 }, { 'N', 23, 5 }, { 'S', 20, 5 },
    { 'H', 3, 5 }, { 'R', 0, 5 }, { 'D', 59, 6 }, { 'L', 51, 6 },
    { 'C', 49, 6 }, { 'U', 45, 6 }, { 'M', 43, 6 }, { 'W', 11, 6 },
    { 'F', 9, 6 }, { 'G', 5, 6 }, { 'Y', 3, 6 }, { 'P', 123, 7 },
    { 'B', 121, 7 }, { '.', 116, 7 }, { 'V', 101, 7 }, { 'K', 100, 7 },
    { '-', 97, 7 }, { '+', 96, 7 }, { '?', 89, 7 }, { '!', 88, 7 },
    { '"', 85, 7 }, { 'X', 84, 7 }, { '0', 21, 7 }, { 'J', 20, 7 },
    { '1', 17, 7 }, { 'Q', 16, 7 }, { '2', 9, 7 }, { 'Z', 8, 7 },
    { '3', 5, 7 }, { '5', 4, 7 }, { '4', 245, 8 }, { '9', 244, 8 },
    { '8', 241, 8 }, { '6', 240, 8 }, { '7', 235, 8 }, { '/', 234, 8 },
};

static uint64_t read_bits(const uint8_t *bytes, unsigned pos, unsigned count)
{
    uint64_t value = 0;
    while (count--) {
        value = (value << 1) | ((bytes[pos / 8u] >> (7u - pos % 8u)) & 1u);
        ++pos;
    }
    return value;
}

static void write_bits(uint8_t *bytes, unsigned pos, unsigned count, unsigned value)
{
    while (count--) {
        bytes[pos / 8u] |= ((value >> count) & 1u) << (7u - pos % 8u);
        ++pos;
    }
}

static uint16_t js8_crc(const uint8_t *bytes)
{
    unsigned crc = 0;
    for (unsigned i = 0; i < 88u; ++i) {
        unsigned carry = crc & 0x800u;
        unsigned bit = i < 75u ? (unsigned)read_bits(bytes, i, 1u) : 0u;
        crc = ((crc << 1) | bit) & 0xfffu;
        if (carry)
            crc ^= 0xc06u;
    }
    return (uint16_t)(crc ^ 42u);
}

static void encode_frame(uint8_t bytes[11], unsigned flags, uint8_t tones[FT8_TX_SYMBOLS])
{
    write_bits(bytes, 72, 3, flags);
    write_bits(bytes, 75, 12, js8_crc(bytes));
    for (unsigned block = 0; block < 3u; ++block)
        fxp_rt_memcpy(tones + block * 36u, costas, sizeof(costas));
    for (unsigned i = 0; i < 29u; ++i) {
        unsigned parity = 0;
        for (unsigned j = 3u * i; j < 3u * i + 3u; ++j) {
            unsigned bit = 0;
            for (unsigned k = 0; k < 11u; ++k) {
                unsigned x = bytes[k] & js8_generator[j][k];
                x ^= x >> 4;
                x ^= x >> 2;
                x ^= x >> 1;
                bit ^= x & 1u;
            }
            parity = (parity << 1) | bit;
        }
        tones[7u + i] = (uint8_t)parity;
        tones[43u + i] = (uint8_t)read_bits(bytes, 3u * i, 3u);
    }
}

int js8_encode_text(const char *text, uint8_t tones[JS8_TX_FRAMES][FT8_TX_SYMBOLS])
{
    if (!text || !text[0])
        return -1;
    int frames = 0;
    while (*text && frames < JS8_TX_FRAMES) {
        uint8_t bytes[11] = { 0x80 };
        unsigned pos = 2;
        while (*text) {
            char ch = *text;
            if (ch >= 'a' && ch <= 'z')
                ch -= 'a' - 'A';
            unsigned c = 0;
            while (c < sizeof(huffman) / sizeof(huffman[0]) && huffman[c].ch != ch)
                ++c;
            if (c == sizeof(huffman) / sizeof(huffman[0]))
                return -1;
            if (pos + huffman[c].len >= JS8_PAYLOAD_BITS)
                break;
            write_bits(bytes, pos, huffman[c].len, huffman[c].bits);
            pos += huffman[c].len;
            ++text;
        }
        for (++pos; pos < JS8_PAYLOAD_BITS; ++pos)
            write_bits(bytes, pos, 1, 1);
        encode_frame(bytes, (frames == 0 ? 1u : 0u) | (*text ? 0u : 2u), tones[frames]);
        ++frames;
    }
    return *text ? -1 : frames;
}

static const uint8_t *symbol_row(const ftx_waterfall_t *wf, const ftx_candidate_t *cand, int block)
{
    return wf->mag + block * wf->block_stride
         + (cand->time_sub * wf->freq_osr + cand->freq_sub) * wf->num_bins + cand->freq_offset;
}

int js8_find_candidates(const ftx_waterfall_t *wf, int cap, ftx_candidate_t *out)
{
    int count = 0;
    for (int t = -3; t <= wf->num_blocks - 72; ++t) {
        for (int ts = 0; ts < wf->time_osr; ++ts) {
            for (int fs = 0; fs < wf->freq_osr; ++fs) {
                for (int f = 0; f + 7 < wf->num_bins; ++f) {
                    ftx_candidate_t cand = { .time_offset = t, .time_sub = ts, .freq_sub = fs, .freq_offset = f };
                    int score = 0;
                    int terms = 0;
                    for (int b = 0; b < 3; ++b) {
                        for (int n = 0; n < 7; ++n) {
                            int block = t + b * 36 + n;
                            if (block < 0 || block >= wf->num_blocks)
                                continue;
                            const uint8_t *row = symbol_row(wf, &cand, block);
                            unsigned tone = costas[n];
                            if (tone > 0) {
                                score += row[tone] - row[tone - 1u];
                                ++terms;
                            }
                            score += row[tone] - row[tone + 1u];
                            ++terms;
                            if (n > 0 && block > 0) {
                                score += row[tone] - symbol_row(wf, &cand, block - 1)[tone];
                                ++terms;
                            }
                        }
                    }
                    cand.score = score / terms;
                    if (cand.score < 11 || (count == cap && cand.score <= out[cap - 1].score))
                        continue;
                    int i = count < cap ? count++ : cap - 1;
                    while (i > 0 && out[i - 1].score < cand.score) {
                        out[i] = out[i - 1];
                        --i;
                    }
                    out[i] = cand;
                }
            }
        }
    }
    return count;
}

static int decode_ldpc(const ftx_waterfall_t *wf, const ftx_candidate_t *cand, uint8_t bytes[11])
{
    float llr[JS8_BITS];
    float messages[JS8_INFO_BITS][7] = {{0}};
    for (int i = 0; i < 58; ++i) {
        int block = cand->time_offset + i + (i < 29 ? 7 : 14);
        if (block < 0 || block >= wf->num_blocks)
            return 0;
        const uint8_t *row = symbol_row(wf, cand, block);
        for (unsigned b = 0; b < 3u; ++b) {
            unsigned mask = 4u >> b;
            int zero = 0, one = 0;
            for (unsigned tone = 0; tone < 8; ++tone) {
                if (tone & mask) {
                    if (row[tone] > one) one = row[tone];
                } else if (row[tone] > zero) {
                    zero = row[tone];
                }
            }
            llr[i * 3 + b] = (float)(zero - one) * 0.2f;
        }
    }
    for (int iter = 0; iter < 18; ++iter) {
        unsigned errors = 0;
        for (unsigned r = 0; r < JS8_INFO_BITS; ++r) {
            unsigned parity = 0;
            for (unsigned j = 0; j < js8_checks[r][0]; ++j)
                parity ^= llr[js8_checks[r][j + 1u]] < 0.0f;
            errors += parity;
        }
        if (errors == 0) {
            for (unsigned b = 0; b < JS8_INFO_BITS; ++b)
                write_bits(bytes, b, 1, llr[JS8_INFO_BITS + b] < 0.0f);
            return js8_crc(bytes) == read_bits(bytes, 75, 12);
        }
        for (unsigned r = 0; r < JS8_INFO_BITS; ++r) {
            unsigned len = js8_checks[r][0];
            unsigned parity = 0, min_index = 0;
            float first = 1e9f, second = 1e9f;
            float extrinsic[7];
            for (unsigned j = 0; j < len; ++j) {
                float v = llr[js8_checks[r][j + 1u]] - messages[r][j];
                extrinsic[j] = v;
                parity ^= v < 0.0f;
                float amp = v < 0.0f ? -v : v;
                if (amp < first) {
                    second = first;
                    first = amp;
                    min_index = j;
                } else if (amp < second) {
                    second = amp;
                }
            }
            for (unsigned j = 0; j < len; ++j) {
                float v = 0.78f * (j == min_index ? second : first);
                if (parity ^ (extrinsic[j] < 0.0f))
                    v = -v;
                messages[r][j] = v;
                llr[js8_checks[r][j + 1u]] = extrinsic[j] + v;
            }
        }
    }
    return 0;
}

/* The FXP v2 file API is sequential. Separate dictionary pages limit each
   lookup to one small read, even for an index near the end of the dictionary. */
static int dict_word(const struct fxp_v2_ctx *k, unsigned idx, char *out, size_t cap)
{
    char path[72];
    fxp_rt_snprintf(path, sizeof(path), FT8_CFG_DIR "\\JSC\\%02X.BIN", idx / 1024u);
    fxp_file_t *file = k->fs.fopen(path, "rb");
    if (!file)
        return -1;
    uint8_t buf[512];
    uint16_t offsets[2] = {0};
    unsigned skip = (idx % 1024u) * 2u;
    int rc = -1;
    while (skip > 0u) {
        unsigned chunk = skip < sizeof(buf) ? skip : sizeof(buf);
        if (k->fs.fread(buf, chunk, file) != chunk)
            goto close;
        skip -= chunk;
    }
    if (k->fs.fread(offsets, sizeof(offsets), file) != sizeof(offsets))
        goto close;
    unsigned current = (idx % 1024u + 2u) * 2u;
    if (offsets[0] < 2050u || offsets[0] < current || offsets[1] <= offsets[0])
        goto close;
    skip = offsets[0] - current;
    while (skip > 0u) {
        unsigned chunk = skip < sizeof(buf) ? skip : sizeof(buf);
        if (k->fs.fread(buf, chunk, file) != chunk)
            goto close;
        skip -= chunk;
    }
    size_t len = offsets[1] - offsets[0];
    if (len >= cap) len = cap - 1u;
    if (k->fs.fread(out, len, file) != len)
        goto close;
    for (size_t i = 0; i < len; ++i) {
        if ((unsigned char)out[i] < 32u || (unsigned char)out[i] > 126u)
            out[i] = '?';
    }
    out[len] = '\0';
    rc = (int)len;
close:
    k->fs.fclose(file);
    return rc;
}

static int unpack_data(const uint8_t *bytes, unsigned flags, const struct fxp_v2_ctx *k, char *text, size_t cap)
{
    int fast = (flags & 4u) != 0u;
    unsigned pos = fast ? 0u : 2u;
    int compressed = fast || read_bits(bytes, 1u, 1u);
    unsigned end = JS8_PAYLOAD_BITS;
    while (end > pos && read_bits(bytes, end - 1u, 1u))
        --end;
    if (end <= pos)
        return 0;
    --end;
    size_t len = 0;
    while (pos < end && len + 1u < cap) {
        if (compressed) {
            unsigned prefix = 0, digit;
            do {
                if (pos + 4u > end)
                    return 0;
                digit = (unsigned)read_bits(bytes, pos, 4);
                pos += 4;
                if (digit >= 7u)
                    prefix = prefix * 9u + digit - 6u;
                if (prefix > 262144u / 7u)
                    return 0;
            } while (digit >= 7u);
            unsigned idx = prefix * 7u + digit;
            if (pos >= end || idx >= 262144u)
                return 0;
            int n = dict_word(k, idx, text + len, cap - len);
            if (n < 0) {
                fxp_rt_strlcpy(text, "[JS8 TEXT: DICTIONARY MISSING]", cap);
                return 1;
            }
            len += (size_t)n;
            if (read_bits(bytes, pos++, 1u) && len + 1u < cap)
                text[len++] = ' ';
        } else {
            unsigned i = 0;
            for (; i < sizeof(huffman) / sizeof(huffman[0]); ++i) {
                if (pos + huffman[i].len <= end && read_bits(bytes, pos, huffman[i].len) == huffman[i].bits)
                    break;
            }
            if (i == sizeof(huffman) / sizeof(huffman[0]))
                return 0;
            text[len++] = huffman[i].ch;
            pos += huffman[i].len;
        }
    }
    text[len] = '\0';
    return len != 0u;
}

static void unpack_call50(uint64_t value, char call[12])
{
    char chars[11];
    for (int i = 10; i >= 0; --i) {
        unsigned base = i == 3 || i == 7 ? 2u : (i == 0 ? 39u : 38u);
        unsigned n = (unsigned)(value % base);
        value /= base;
        chars[i] = base == 2u ? (n ? '/' : ' ') : alphabet[n];
    }
    unsigned len = 0;
    for (unsigned i = 0; i < sizeof(chars); ++i) {
        if (chars[i] != ' ')
            call[len++] = chars[i];
    }
    call[len] = '\0';
}

static void unpack_call28(unsigned value, unsigned portable, char call[14])
{
    enum { CALL_BASE = 37 * 36 * 10 * 27 * 27 * 27 };
    if (value >= CALL_BASE) {
        static const char *const groups[] = {
            "<....>", "<....>", "@ALLCALL", "@JS8NET",
            "@DX/NA", "@DX/SA", "@DX/EU", "@DX/AS", "@DX/AF", "@DX/OC", "@DX/AN",
            "@REGION/1", "@REGION/2", "@REGION/3",
            "@GROUP/0", "@GROUP/1", "@GROUP/2", "@GROUP/3", "@GROUP/4",
            "@GROUP/5", "@GROUP/6", "@GROUP/7", "@GROUP/8", "@GROUP/9",
            "@COMMAND", "@CONTROL", "@NET", "@NTS",
            "@RESERVE/0", "@RESERVE/1", "@RESERVE/2", "@RESERVE/3", "@RESERVE/4",
            "@APRSIS", "@RAGCHEW", "@JS8", "@EMCOMM", "@ARES", "@MARS", "@AMRRON",
            "@RACES", "@RAYNET", "@RADAR", "@SKYWARN", "@CQ", "@HB", "@QSO",
            "@QSOPARTY", "@CONTEST", "@FIELDDAY", "@SOTA", "@IOTA", "@POTA", "@QRP", "@QRO",
        };
        unsigned idx = value - CALL_BASE;
        const char *special = idx < sizeof(groups) / sizeof(groups[0]) ? groups[idx] : "<....>";
        fxp_rt_strlcpy(call, special, 14u);
        return;
    }
    static const uint8_t bases[] = {37, 36, 10, 27, 27, 27};
    char chars[6];
    for (int i = 5; i >= 0; --i) {
        unsigned n = value % bases[i];
        value /= bases[i];
        chars[i] = alphabet[n + (i > 2 ? 10u : 0u)];
    }
    unsigned len = 0;
    for (unsigned i = 0; i < sizeof(chars); ++i) {
        if (chars[i] != ' ')
            call[len++] = chars[i];
    }
    call[len] = '\0';
    if (len >= 3u && call[0] == '3' && call[1] == 'D' && call[2] == '0') {
        fxp_rt_memmove(call + 3, call + 2, len - 1u);
        call[2] = 'A';
        ++len;
    } else if (len >= 2u && call[0] == 'Q' && call[1] >= 'A' && call[1] <= 'Z') {
        fxp_rt_memmove(call + 2, call + 1, len);
        call[0] = '3';
        call[1] = 'X';
        ++len;
    }
    if (portable)
        fxp_rt_strlcpy(call + len, "/P", 14u - len);
}

int js8_unpack_frame(const uint8_t bytes[11], const struct fxp_v2_ctx *k, char *text, size_t cap)
{
    unsigned flags = bytes[9] >> 5;
    if ((flags & 4u) || (bytes[0] & 0x80u))
        return unpack_data(bytes, flags, k, text, cap);
    unsigned type = bytes[0] >> 5;
    if (type == 3u) {
        static const char *const commands[] = {
            "SNR?", "DIT DIT", "NACK", "HEARING?", "GRID?", ">", "STATUS?", "STATUS",
            "HEARING", "MSG", "MSG TO:", "QUERY", "QUERY MSGS", "QUERY CALL", "ACK", "GRID",
            "INFO?", "INFO", "FB", "HW CPY?", "SK", "RR", "QSL?", "QSL",
            "CMD", "SNR", "NO", "YES", "73", "HEARTBEAT SNR", "AGN?", "",
        };
        char from[14], to[14];
        unsigned cmd = (unsigned)read_bits(bytes, 59, 5);
        unsigned extra = bytes[8] & 63u;
        unpack_call28((unsigned)read_bits(bytes, 3, 28), bytes[8] & 128u, from);
        unpack_call28((unsigned)read_bits(bytes, 31, 28), bytes[8] & 64u, to);
        if (extra)
            fxp_rt_snprintf(text, cap, "%s: %s %s %d", from, to, commands[cmd], (int)extra - 31);
        else
            fxp_rt_snprintf(text, cap, "%s: %s %s", from, to, commands[cmd]);
        return 1;
    }
    char call[12];
    unpack_call50(read_bits(bytes, 3, 50), call);
    if (!call[0])
        return 0;
    unsigned info = (unsigned)read_bits(bytes, 53, 16);
    unsigned grid = info & 0x7fffu;
    char loc[5] = "";
    if (grid < 32400u && type != 2u) {
        unsigned lon = 179u - grid / 180u;
        unsigned lat = grid % 180u;
        loc[0] = 'A' + lon / 10u;
        loc[1] = 'A' + lat / 10u;
        loc[2] = '0' + lon % 10u;
        loc[3] = '0' + lat % 10u;
    }
    static const char *const cq[] = { "CQ CQ CQ", "CQ DX", "CQ QRP", "CQ CONTEST",
                                      "CQ FIELD", "CQ FD", "CQ CQ", "CQ" };
    const char *label = type == 0u ? ((info & 0x8000u) ? cq[bytes[8] & 7u] : "HB") : "CALL";
    fxp_rt_snprintf(text, cap, "%s %s %s", label, call, loc);
    return 1;
}

int js8_decode_candidate(const ftx_waterfall_t *wf, const ftx_candidate_t *cand,
                         uint8_t bytes[11], uint16_t *hash)
{
    fxp_rt_memset(bytes, 0, 11u);
    if (!decode_ldpc(wf, cand, bytes))
        return 0;
    /* Include the frame flags via the CRC. A second fold reduces collisions
       between different frames sharing a 12-bit CRC. */
    *hash = (uint16_t)(js8_crc(bytes) ^ ((uint16_t)bytes[0] << 8) ^ bytes[4]);
    return 1;
}
