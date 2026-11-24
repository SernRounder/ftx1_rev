#include "cw_decode.h"

enum { DOT_Q = 256, SEGMENT_DOTS = 5 * 3, REACQUIRE_STEPS = 500 };
#ifndef CW_VFP
/* Keep the four-sample sum and use four more fractional bits in the
   recurrence. Its amplitude scale is therefore 64, and power uses 64². */
enum { PCM_SCALE = 16, POWER_SHIFT = 12 };
#endif

/* 2*cos(2*pi*f/4000), from 300 to 1100 Hz in 25 Hz steps. */
#ifdef CW_VFP
static const double coefficient[TONES] = {
    1.7820130483767358, 1.7449920141455944, 1.7052803287081844,
    1.6629392246050905, 1.6180339887498949, 1.5706338617614899,
    1.5208119312000619, 1.4686450188713711, 1.4142135623730951,
    1.3576014910658836, 1.2988960966603673, 1.2381878986196679,
    1.1755705045849463, 1.1111404660392046, 1.0449971294318978,
    0.97724248299390992, 0.90798099947909361, 0.83731947507485627,
    0.76536686473017967, 0.69223411415498604, 0.61803398874989490,
    0.54288089973014864, 0.46689072771181095, 0.39018064403225666,
    0.31286893008046185, 0.23507479491567540, 0.15691819145569000,
    0.078519631518137331, 0.0000000000000000, -0.078519631518137095,
    -0.15691819145568975, -0.23507479491567515, -0.31286893008046163,
};
#else
static const int16_t coefficient[TONES] = {
    29197, 28590, 27939, 27246, 26510, 25733, 24917, 24062, 23170,
    22243, 21281, 20286, 19261, 18205, 17121, 16011, 14876, 13719,
    12540, 11342, 10126, 8895, 7650, 6393, 5126, 3851, 2571,
    1286, 0, -1286, -2571, -3851, -5126,
};
#endif

static unsigned difference(unsigned a, unsigned b)
{
    return a < b ? b - a : a - b;
}

void cw_reset(struct cw_decoder *d)
{
    unsigned char *bytes = (void *)d;
    for (unsigned i = 0; i < sizeof(*d); ++i)
        bytes[i] = 0;
}

void cw_discontinuity(struct cw_decoder *d)
{
    d->fill = d->mark = d->started = d->ticks = d->level = 0;
    d->peak = d->noise = 0;
    d->key_score = 0;
    d->hop = d->scans = d->mark_age = 0;
    d->decimation = d->input_sum = d->locked = 0;
    d->votes = 0;
    d->run_count = d->run_write = d->marks = d->timing = d->unit = 0;
    d->gap_unit = 0;
    d->letter = d->length = d->pending_space = d->gap_done = 0;
}

static cw_power power_at(const struct cw_decoder *d, unsigned bin, unsigned count,
                         unsigned behind)
{
#ifdef CW_VFP
    const double coef = coefficient[bin];
    double a = 0, b = 0;
#else
    const int coef = coefficient[bin];
    int32_t a = 0, b = 0;
#endif
    unsigned position = (d->cursor + CW_AUDIO - behind - count) % CW_AUDIO;
    for (unsigned i = 0; i < count; ++i) {
#ifdef CW_VFP
        const double next = d->audio[position++] + coef * a - b;
#else
        const int32_t scaled = d->audio[position++] * PCM_SCALE;
        const int32_t feedback = (int32_t)(((int64_t)coef * a + (1 << 13)) >> 14);
        const int32_t next = scaled + feedback - b;
#endif
        b = a;
        a = next;
        if (position == CW_AUDIO)
            position = 0;
    }
#ifdef CW_VFP
    return a * a + b * b - coef * a * b;
#else
    const int64_t cross = (((int64_t)coef * a) >> 14) * b;
    return ((int64_t)a * a + (int64_t)b * b - cross) >> POWER_SHIFT;
#endif
}

static cw_power power(const struct cw_decoder *d, unsigned bin, unsigned count)
{
    return power_at(d, bin, count, 0);
}

/* The two strongest bins are excluded from the spectral floor so the keying
   tone itself and one spurious spike cannot raise the floor against
   themselves. */
static cw_power spectral_floor(const struct cw_decoder *d)
{
#ifdef CW_VFP
    double sum = 0;
#else
    uint64_t sum = 0;
#endif
    cw_power top = 0, runner = 0;
    for (unsigned bin = 0; bin < TONES; ++bin) {
        const cw_power value = d->bins[bin];
        sum += value;
        if (value > top) {
            runner = top;
            top = value;
        } else if (value > runner)
            runner = value;
    }
    return (cw_power)((sum - top - runner) / (TONES - 2));
}

static void sweep(struct cw_decoder *d)
{
    unsigned winner = 0;
    for (unsigned bin = 0; bin < TONES; ++bin) {
        d->bins[bin] = power(d, bin, CW_WINDOW);
        if (d->bins[bin] > d->bins[winner])
            winner = bin;
    }
    const cw_power noise = spectral_floor(d);
    d->strongest = winner;
    /* Convert the 60 ms noise estimate to the 20 ms window's scale. */
    d->noise = noise / 3;
    if (!d->locked && d->bins[winner] / 9 >= noise && d->bins[winner] >= 8) {
        d->votes = winner == d->candidate ? d->votes + 1 : 1;
        d->candidate = winner;
        const unsigned strong = d->bins[winner] / 12 >= noise &&
                                power(d, winner, CW_WINDOW / 3) / 32 >= d->noise;
        if (d->votes >= 3 || strong) {
            d->tone = winner;
            d->locked = 1;
            d->weak = !strong;
            d->votes = 0;
            d->mark_age = 0;
        }
    } else if (!d->locked) {
        d->votes = 0;
    }
#ifdef CW_VFP
    else if (difference(winner, d->tone) == 1 &&
             d->bins[winner] >= 2 * d->bins[d->tone] &&
             d->bins[winner] >= 12 * noise) {
        /* A nearby bin can win the first scan when a mark is still rising.
           Move only after repeated evidence from the same neighboring bin. */
        d->votes = winner == d->candidate ? d->votes + 1 : 1;
        d->candidate = winner;
        if (d->votes >= 3) {
            d->tone = winner;
            d->votes = 0;
        }
    } else {
        d->votes = 0;
    }
#endif
}

static void append(struct cw_decoder *d, char value)
{
    if (d->new_segment) {
        d->text_row = (d->text_row + 1) % CW_SEGMENTS;
        d->text_length[d->text_row] = 0;
        d->text_written[d->text_row] = 0;
        d->text_done &= ~(1u << d->text_row);
        if (d->text_count < CW_SEGMENTS)
            ++d->text_count;
        d->new_segment = 0;
    } else if (!d->text_count) {
        d->text_count = 1;
    }
    unsigned *const length = &d->text_length[d->text_row];
    char *const row = d->text[d->text_row];
    if (*length == CW_COLUMNS) {
        for (unsigned i = 1; i < CW_COLUMNS; ++i)
            row[i - 1] = row[i];
        --*length;
    }
    row[(*length)++] = value;
    row[*length] = 0;
    ++d->text_written[d->text_row];
}

/* A letter flushed with full timing confidence prints as-is; one flushed
   from a collapsed or overlong code prints in lowercase so weak material
   still reaches the operator instead of being dropped silently. */
static void flush_letter(struct cw_decoder *d, int confident)
{
    /* Index a binary Morse tree rooted at 1, dot = left, dash = right. */
    static const char tree[] =
        "??ETIANMSURWDKGOHVF?L?PJBXCYZQ??"
        "54?3???2???????16???????7???8?90";
    if (!d->length)
        return;
    if (d->pending_space && d->text_count && !d->new_segment)
        append(d, ' ');
    char value = d->letter < sizeof(tree) - 1 ? tree[d->letter] : '?';
    if (!confident && value >= 'A' && value <= 'Z')
        value += 'a' - 'A';
    append(d, value);
    d->pending_space = d->length = d->letter = 0;
}

static void finish_segment(struct cw_decoder *d)
{
    /* The next decoded character opens the row. Idle audio cannot enqueue
       blank rows or push a previous segment out of the three-row history. */
    d->new_segment = d->text_count != 0;
    if (d->new_segment)
        d->text_done |= 1u << d->text_row;
    d->pending_space = 0;
}

static void consume(struct cw_decoder *d, unsigned mark, unsigned duration)
{
    if (mark) {
        if (d->length >= 6) {
            /* More keying elements than any Morse letter: emit the partial
               code as a low-confidence guess and restart on this element. */
            flush_letter(d, 0);
        }
        const unsigned node = d->length ? d->letter : 1;
        d->letter = 2 * node + (duration >= 2 * d->unit);
        ++d->length;
        return;
    }
    /* Gap classification lives on its own clock: tone-gate clipping
       shortens marks and lengthens gaps by the same absolute amount, so a
       single unit cannot serve both domains. The ratio between element,
       letter, and word gaps survives clipping; comparing them against a
       gap-domain unit preserves it. */
    if (duration >= 2 * d->gap_unit)
        flush_letter(d, 1);
    if (duration > SEGMENT_DOTS * d->gap_unit)
        finish_segment(d);
    else if (duration >= 5 * d->gap_unit && !d->new_segment)
        d->pending_space = 1;
}

static void remember(struct cw_decoder *d, unsigned mark, unsigned ticks)
{
    d->runs[d->run_write++ % CW_RUNS] = (struct cw_run){ticks, mark};
    if (d->run_count < CW_RUNS)
        ++d->run_count;
    if (mark)
        ++d->marks;
}

static unsigned estimate(const struct cw_decoder *d)
{
    unsigned best = ~0u, unit = 0;
    /* 10 WPM covers slow hand-sent practice traffic; 45 covers fast bug
       sending. Keying ratios are scale-invariant, so a wrong initial guess
       still adapts after lock. */
    for (unsigned wpm = 10; wpm <= 45; ++wpm) {
        const unsigned dot = 240 * DOT_Q / wpm;
        unsigned score = 0;
        for (unsigned i = d->run_write - d->run_count; i != d->run_write; ++i) {
            const struct cw_run run = d->runs[i % CW_RUNS];
            const unsigned duration = run.ticks * DOT_Q;
            if (!run.mark && duration >= 4 * dot)
                continue;
            const unsigned short_error = difference(duration, dot);
            const unsigned long_error = difference(duration, 3 * dot);
            const unsigned error = short_error < long_error ? short_error : long_error;
            unsigned relative = error * 32 / dot;
            if (relative > 64)
                relative = 64;
            score += run.mark ? 4 * relative : relative;
        }
        if (score < best) {
            best = score;
            unit = dot;
        }
    }
    return unit;
}

/* Pull the tracked dot length toward a fresh measurement: halfway when
   far off, a fine trim when close. Unstable fists and gate-clipped marks
   move the estimate faster than an eighth-weight blend can follow. */
static unsigned blend_unit(unsigned unit, unsigned measured)
{
    return difference(measured, unit) * 4 > unit ? (unit + measured) / 2
                                                 : (7 * unit + measured) / 8;
}

static void run_ended(struct cw_decoder *d, unsigned mark, unsigned ticks)
{
    /* Even a 60 WPM dot lasts ~21 ms, while gate leakage on broadband noise
       survives only a couple of correlated 5 ms analysis steps. Runs shorter
       than three steps are noise, not keying. */
    if (ticks < 3)
        return;
    const unsigned duration = ticks * DOT_Q;
    if (!d->timing) {
        if (mark && ticks >= 240 / 45)
            d->mark_age = 0;
        remember(d, mark, ticks);
        if (d->marks < 6)
            return;
        d->unit = estimate(d);
        d->gap_unit = d->unit;
        d->timing = 1;
        for (unsigned i = d->run_write - d->run_count; i != d->run_write; ++i) {
            const struct cw_run run = d->runs[i % CW_RUNS];
            consume(d, run.mark, run.ticks * DOT_Q);
        }
        return;
    }
    if (mark) {
        const unsigned measured = duration >= 2 * d->unit ? duration / 3 : duration;
        if (difference(measured, d->unit) * 2 <= d->unit) {
            d->unit = blend_unit(d->unit, measured);
            d->mark_age = 0;
        } else {
            /* Timing collapsed: keep the partial letter visible as a
               lowercase guess, then retrain from a clean slate. */
            d->timing = d->marks = d->run_count = 0;
            flush_letter(d, 0);
            d->length = d->letter = 0;
            remember(d, mark, ticks);
            return;
        }
    } else if (duration * 4 >= d->unit * 3 &&
               difference(duration, d->gap_unit) * 4 <= d->gap_unit * 3) {
        /* Element gaps carry their own clock and arrive more often than
           marks. Tracking them in the gap domain keeps element/letter
           classification correct when the tone gate clips marks short or
           the fist drifts, which is what stops runs of single-dot "e".
           Letter and word gaps fall outside the window and never blend. */
        d->gap_unit = blend_unit(d->gap_unit, duration);
    }
    /* The gap estimate may adapt to clipped envelopes, but short noise
       holes cannot pull it below the element time of the marks. */
    if (d->gap_unit * 4 < d->unit * 3)
        d->gap_unit = d->unit * 3 / 4;
    consume(d, mark, duration);
}

#ifdef CW_DEBOUNCE
/* The caller applies a lower gate while keyed. Require consecutive hops
   across that gate to commit an edge, restarting on any contrary hop. */
static unsigned key_state(struct cw_decoder *d, cw_power tone, cw_power gate)
{
    const unsigned observed = tone >= gate;
    if (observed == d->mark) {
        d->key_score = 0;
        return d->mark;
    }
    int hops = d->weak ? 4 : 2;
    /* Bridge a brief dropout after a mark has already passed dot length. */
    const unsigned elapsed = d->ticks * DOT_Q;
    if (!d->weak && d->timing && d->mark && d->unit >= 10 * DOT_Q &&
        elapsed > d->unit && elapsed < 3 * d->unit)
        hops = 7;
    if (++d->key_score < hops)
        return d->mark;
    d->key_score = 0;
    return observed;
}
#else
/* Two-state max-log filter: the state scores describe key up/down. The
   switch cost bounds prior odds; each observation adds an approximate
   log likelihood ratio from the tone power relative to the noise gate. */
static unsigned key_state(struct cw_decoder *d, cw_power tone, cw_power gate)
{
    int cost = d->weak ? 12 : 5;
    /* A transition midway through a likely dash has lower prior odds.
       The long weak-signal window already smooths brief dropouts. */
    if (!d->weak && d->timing && d->mark && d->unit >= 10 * DOT_Q && d->ticks * DOT_Q > d->unit &&
        d->ticks * DOT_Q < 3 * d->unit)
        cost += 24;
    int prior = d->key_score;
    if (prior > cost)
        prior = cost;
    if (prior < -cost)
        prior = -cost;
    /* Saturation prevents a single strong spike from opening the gate. */
#ifdef CW_VFP
    const int margin = tone >= 2 * gate ? 2 : (int)(2 * tone / gate) - 2;
#else
    const int margin = tone >= 2 * gate ? 2 : tone >= gate ? 0 : tone >= (gate + 1) / 2 ? -1 : -2;
#endif
    const int evidence = (tone >= gate ? 6 : -6) + margin;
    d->key_score = prior + evidence;
    return d->mark ? d->key_score > -cost : d->key_score >= cost;
}
#endif

static void detect_key(struct cw_decoder *d, unsigned behind)
{
    /* Integrate weak tones longer while retaining short edges at high speed. */
    const unsigned width = d->weak ? CW_WINDOW : CW_WINDOW / 3;
    const unsigned available = d->fill - behind;
    const unsigned count = available < width ? available : width;
    const cw_power tone = power_at(d, d->tone, count, behind) / (d->weak ? 9 : 1);
    const cw_power noise = d->noise;
#ifdef CW_VFP
    d->peak *= 63.0 / 64;
#else
    d->peak -= d->peak / 64 + (d->peak % 64 != 0);
#endif
    if (tone > d->peak && tone / 4 >= noise)
        d->peak = tone;
    const cw_power threshold = d->peak / (d->weak ? 8u : d->mark ? 4u : 3u);
    const unsigned ratio = d->weak ? (d->mark ? 1u : 2u) : (d->mark ? 4u : 6u);
    cw_power gate = ratio * noise;
    d->level = d->peak >= 4 ? 1 + (unsigned)(d->peak / 4096) : 0;
    if (gate < threshold)
        gate = threshold;
    if (gate < 4)
        gate = 4;
    const unsigned signal = key_state(d, tone, gate);
    if (d->ticks < UINT16_MAX)
        ++d->ticks;
    if (signal != d->mark) {
        if (d->started)
            run_ended(d, d->mark, d->ticks);
        d->mark = signal;
        d->started = 1;
        d->gap_done = 0;
        d->ticks = !d->timing && !d->marks && signal ? (d->weak ? 8u : 2u) : 0;
    }
    if (d->timing && !d->mark) {
        const unsigned silence = d->ticks * DOT_Q;
        if (!d->gap_done && silence >= 3 * d->gap_unit) {
            flush_letter(d, 1);
            d->gap_done = 1;
        }
        if (!d->new_segment && silence > SEGMENT_DOTS * d->gap_unit)
            finish_segment(d);
    }
}

static void analyze(struct cw_decoder *d)
{
    if ((d->scans++ & 1u) == 0)
        sweep(d);
    if (!d->locked)
        return;
#ifdef CW_VFP
    if (!d->replayed) {
        d->replayed = 1;
        /* Reuse the new lock and its noise estimate for past audio. Keep
           the current hop for the same path used by subsequent live hops. */
        unsigned hops = (d->fill - 1) / CW_HOP;
        if (hops > CW_REPLAY_HOPS)
            hops = CW_REPLAY_HOPS;
        while (hops) {
            detect_key(d, hops * CW_HOP);
            --hops;
        }
    }
#endif
    detect_key(d, 0);
    if (++d->mark_age >= REACQUIRE_STEPS) {
        flush_letter(d, 1);
        cw_discontinuity(d);
    }
}

void cw_feed(struct cw_decoder *d, const int16_t *audio, unsigned count)
{
    for (unsigned i = 0; i < count; ++i) {
        d->input_sum += audio[i];
        if (++d->decimation != CW_DECIMATION)
            continue;
#ifdef CW_VFP
        /* Preserve both fractional bits of the four-sample mean. */
        d->audio[d->cursor++] = d->input_sum * (1.0 / CW_DECIMATION);
#else
        d->audio[d->cursor++] = d->input_sum;
#endif
        d->input_sum = d->decimation = 0;
        if (d->cursor == CW_AUDIO)
            d->cursor = 0;
        if (d->fill < CW_AUDIO)
            ++d->fill;
        if (++d->hop == CW_HOP) {
            d->hop = 0;
            if (d->fill >= CW_WINDOW)
                analyze(d);
        }
    }
}

unsigned cw_wpm(const struct cw_decoder *d)
{
    return d->timing ? (240 * DOT_Q + d->unit / 2) / d->unit : 0;
}

unsigned cw_tone_hz(const struct cw_decoder *d)
{
    return FIRST_HZ + d->tone * HZ_STEP;
}

unsigned cw_strongest_hz(const struct cw_decoder *d)
{
    return FIRST_HZ + d->strongest * HZ_STEP;
}

unsigned cw_level(const struct cw_decoder *d)
{
    return d->level;
}
