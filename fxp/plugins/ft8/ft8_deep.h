/* SPDX-License-Identifier: MIT */
#ifndef FXP_FT8_DEEP_H
#define FXP_FT8_DEEP_H

#include "ft8_app.h"
#include <ft8/message.h>

#define FT8_DEEP_MAX_CANDS 600

struct ft8_deep;

struct ft8_deep_result {
    ftx_message_t message;
    float frequency_hz;
    int32_t start_sample;     /* first sample of the Costas array, 8 kHz units */
    uint8_t hits;             /* Costas symbols (of 21) matching at the decoded sync point */
    int8_t snr_db;            /* 79-symbol full-frame SNR estimate, 2.5 kHz reference */
    uint8_t ap_type;          /* 0=normal, 1..6=WSJT-X AP type, 7=cross-slot a7 */
};

struct ft8_deep *ft8_deep_create(const float *sin_lut, uint32_t sin_lut_size);
float *ft8_deep_fft_scratch(struct ft8_deep *deep);

/* Configure QSO-aware AP + priority window for the upcoming slot decode. */
void ft8_deep_set_qso(struct ft8_deep *deep, const struct ft8_deep_qso_ctx *qso);

/* Build the channelizer spectra for one pass; call at the start of each pass. */
void ft8_deep_begin(struct ft8_deep *deep, const int16_t *pcm, uint32_t length);

/* Coarse candidates from the plugin waterfall (uint8 dB*2, 80 ms steps), with QSO priority. */
int ft8_deep_candidates(struct ft8_deep *deep, const uint8_t *wf_mag, uint32_t steps, float sync_min,
                        float frequency_hz[FT8_DEEP_MAX_CANDS], float xdt_s[FT8_DEEP_MAX_CANDS],
                        float sync[FT8_DEEP_MAX_CANDS]);

/* Fine sync and decode of one candidate; 1 when a CRC-valid, false-decode-filtered message is found. */
int ft8_deep_decode(struct ft8_deep *deep, float frequency_hz, float xdt_s, struct ft8_deep_result *out);

/* Record a decoded station for next same-parity slot (30s later) cross-slot a7 AP matching. */
void ft8_deep_a7_record(struct ft8_deep *deep, uint8_t parity, float freq_hz, int32_t start_sample,
                        const char *decoded_text);

/* Probe remembered stations from the previous same-parity slot (a7 AP pass).
 * Returns number of remembered entries eligible; call ft8_deep_a7_try() per index. */
int ft8_deep_a7_count(const struct ft8_deep *deep, uint8_t parity);
int ft8_deep_a7_try(struct ft8_deep *deep, uint8_t parity, int idx, struct ft8_deep_result *out);

const int16_t *ft8_deep_pcm(struct ft8_deep *deep);
uint32_t ft8_deep_len(struct ft8_deep *deep);

/* Subtract a decoded waveform from pcm in place (fast decimated complex-gain tracking). */
void ft8_deep_subtract(struct ft8_deep *deep, int16_t *pcm, uint32_t length, const uint8_t *tones,
                       float f0, float t_start);

#endif
