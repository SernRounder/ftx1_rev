#include "aprs.h"

enum { FLAG = 0x7e, TABLE_BITS = 8, TABLE_SIZE = 1 << TABLE_BITS };

static const int16_t sine[TABLE_SIZE / 4 + 1] = {
    0, 804, 1608, 2410, 3212, 4011, 4808, 5602,
    6393, 7179, 7962, 8739, 9512, 10278, 11039, 11793,
    12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530,
    18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
    23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790,
    27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
    30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971,
    32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
    32767
};

static int16_t osc(unsigned index)
{
    unsigned quadrant = (index >> 6) & 3u;
    unsigned i = index & 63u;
    int16_t value = sine[(quadrant & 1u) ? 64u - i : i];
    return (quadrant & 2u) ? (int16_t)-value : value;
}

static uint32_t step_hz(unsigned hz)
{
    /* All frequencies in this modem are multiples of 20 Hz. */
    return ((hz / 20u) * (UINT32_MAX / (APRS_RATE / 20u)));
}

static void frame_bit(struct aprs_hdlc *h, unsigned bit)
{
    if (!h->receiving)
        return;
    if (h->ones == 5) {
        h->ones = 0;
        if (bit)
            h->receiving = 0;
        return;
    }
    h->ones = bit ? h->ones + 1u : 0u;
    h->octet = (uint8_t)(h->octet | (bit << h->bits++));
    if (h->bits == 8) {
        if (h->bytes < APRS_MAX_FRAME)
            h->frame[h->bytes++] = h->octet;
        else
            h->receiving = 0;
        h->bits = h->octet = 0;
    }
}

static void hdlc_bit(struct aprs_rx *rx, struct aprs_hdlc *h, unsigned bit)
{
    /* Hold eight wire bits so flag bits are never passed to the de-stuffer. */
    if (h->pending == 8)
        frame_bit(h, h->shift & 1u);
    else
        ++h->pending;
    if (h->seen < 8)
        ++h->seen;
    h->shift = (uint8_t)((h->shift >> 1) | (bit << 7));
    if (h->seen == 8 && h->shift == FLAG) {
        if (h->receiving && h->bytes >= 19 && h->bits == 0)
            rx->frame(h->frame, h->bytes, rx->user);
        h->pending = h->ones = h->bits = h->octet = 0;
        h->bytes = 0;
        h->receiving = 1;
    }
}

static float filtered_power(struct aprs_filter *f, int16_t sample, unsigned pos)
{
    unsigned index = f->phase >> (32u - TABLE_BITS);
    int16_t i = (int16_t)(((int32_t)sample * osc(index)) >> 15);
    int16_t q = (int16_t)(((int32_t)sample * osc(index + TABLE_SIZE / 4)) >> 15);
    f->phase += f->step;
    f->i_sum += i - f->i_hist[pos];
    f->q_sum += q - f->q_hist[pos];
    f->i_hist[pos] = i;
    f->q_hist[pos] = q;
    float fi = (float)f->i_sum, fq = (float)f->q_sum;
    return fi * fi + fq * fq;
}

static void symbol_clock(struct aprs_rx *rx, struct aprs_demod *d, unsigned polarity)
{
    int32_t clock = d->clock;
    if (polarity != d->polarity) {
        d->polarity = (uint8_t)polarity;
        int32_t error = clock > APRS_RATE / 2 ? clock - APRS_RATE : clock;
        clock -= d->synchronized ? error / 4 : error;
        if (clock < 0)
            clock += APRS_RATE;
        if (clock >= APRS_RATE)
            clock -= APRS_RATE;
        d->synchronized = 1;
    }
    int32_t next = clock + APRS_BAUD;
    if (d->synchronized && clock < APRS_RATE / 2 && next >= APRS_RATE / 2) {
        hdlc_bit(rx, &d->hdlc, polarity == d->previous);
        d->previous = (uint8_t)polarity;
    }
    d->clock = next >= APRS_RATE ? next - APRS_RATE : next;
}

void aprs_rx_reset(struct aprs_rx *rx, aprs_frame_fn frame, void *user)
{
    static const int offsets[APRS_DECODERS] = {0, -60, 60, -120, 120};
    fxp_rt_memset(rx, 0, sizeof(*rx));
    rx->frame = frame;
    rx->user = user;
    for (unsigned n = 0; n < APRS_DECODERS; ++n) {
        rx->demod[n].tone[0].step = step_hz((unsigned)(APRS_MARK + offsets[n]));
        rx->demod[n].tone[1].step = step_hz((unsigned)(APRS_SPACE + offsets[n]));
    }
}

static void sample_rx(struct aprs_rx *rx, int16_t sample)
{
    unsigned pos = rx->cursor;
    int32_t scaled = sample >> 5;
    uint32_t power = (uint32_t)(scaled * scaled);
    rx->power = rx->power - rx->power_history[pos] + power;
    rx->power_history[pos] = power;
    rx->cursor = pos + 1u == APRS_WINDOW ? 0u : pos + 1u;
    if (rx->warmup < APRS_WINDOW)
        ++rx->warmup;

    float best = 0.0f;
    for (unsigned n = 0; n < APRS_DECODERS; ++n) {
        struct aprs_demod *d = &rx->demod[n];
        float low = filtered_power(&d->tone[0], sample, pos);
        float high = filtered_power(&d->tone[1], sample, pos);
        float sum = low + high;
        if (sum > best)
            best = sum;
        if (rx->warmup == APRS_WINDOW)
            symbol_clock(rx, d, high > low);
    }
    /* Sustained in-band audio also protects non-APRS signals on the channel. */
    if (rx->power > APRS_WINDOW * 4u && best > (float)rx->power * (1024.0f * APRS_WINDOW * 0.19f)) {
        if (rx->busy_run < APRS_RATE / 50)
            ++rx->busy_run;
        else
            rx->busy_hold = APRS_RATE * 18u / 100u;
    } else {
        rx->busy_run = 0;
        if (rx->busy_hold)
            --rx->busy_hold;
        if (!rx->busy_hold && rx->power == 0) {
            for (unsigned n = 0; n < APRS_DECODERS; ++n) {
                struct aprs_demod *d = &rx->demod[n];
                if (d->synchronized) {
                    d->synchronized = 0;
                    d->hdlc.pending = d->hdlc.seen = d->hdlc.receiving = 0;
                }
            }
        }
    }
}

void aprs_rx_feed(struct aprs_rx *rx, const int16_t *pcm, size_t size)
{
    for (size_t i = 0; i < size; ++i)
        sample_rx(rx, pcm[i]);
}

int aprs_rx_busy(const struct aprs_rx *rx)
{
    return rx->busy_hold != 0;
}

static void append_flag(struct aprs_tx *tx)
{
    for (unsigned i = 0; i < 8; ++i)
        tx->bits[tx->count++] = (FLAG >> i) & 1u;
}

int aprs_tx_prepare(struct aprs_tx *tx, const uint8_t *frame, size_t size)
{
    enum { LEAD_FLAGS = 12, TAIL_FLAGS = 3 };
    if (size < 19 || size * 10u + 8u * (LEAD_FLAGS + TAIL_FLAGS) > APRS_TX_BITS)
        return 0;
    tx->count = tx->bit = tx->clock = tx->tone = tx->phase = 0;
    for (unsigned i = 0; i < LEAD_FLAGS; ++i)
        append_flag(tx);
    unsigned ones = 0;
    for (size_t i = 0; i < size; ++i) {
        for (unsigned b = 0; b < 8; ++b) {
            unsigned bit = (frame[i] >> b) & 1u;
            tx->bits[tx->count++] = (uint8_t)bit;
            ones = bit ? ones + 1u : 0u;
            if (ones == 5u) {
                tx->bits[tx->count++] = 0;
                ones = 0;
            }
        }
    }
    for (unsigned i = 0; i < TAIL_FLAGS; ++i)
        append_flag(tx);
    tx->tone = tx->bits[0] ^ 1u;
    return 1;
}

size_t aprs_tx_pull(struct aprs_tx *tx, int16_t *pcm, size_t size)
{
    const uint32_t step[2] = {step_hz(APRS_MARK), step_hz(APRS_SPACE)};
    size_t i = 0;
    for (; i < size && tx->bit < tx->count; ++i) {
        /* About 30 percent of full scale into the host's 16 kHz TX stream. */
        pcm[i] = (int16_t)((osc(tx->phase >> (32u - TABLE_BITS)) * 3) / 10);
        tx->phase += step[tx->tone];
        tx->clock += APRS_BAUD;
        if (tx->clock >= APRS_RATE) {
            tx->clock -= APRS_RATE;
            ++tx->bit;
            if (tx->bit < tx->count)
                tx->tone ^= tx->bits[tx->bit] ^ 1u;
        }
    }
    return i;
}
