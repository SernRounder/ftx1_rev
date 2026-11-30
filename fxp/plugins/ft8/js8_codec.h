#ifndef FXP_JS8_CODEC_H
#define FXP_JS8_CODEC_H

#include "ft8_app.h"
#include <ft8/decode.h>

/* Normal submode, 15 s slots and 79 symbols. */
int js8_encode_text(const char *text, uint8_t tones[JS8_TX_FRAMES][FT8_TX_SYMBOLS]);
int js8_find_candidates(const ftx_waterfall_t *wf, int cap, ftx_candidate_t *out);
int js8_decode_candidate(const ftx_waterfall_t *wf, const ftx_candidate_t *cand,
                         uint8_t bytes[11], uint16_t *hash);
int js8_unpack_frame(const uint8_t bytes[11], const struct fxp_v2_ctx *k, char *text, size_t cap);

#endif
