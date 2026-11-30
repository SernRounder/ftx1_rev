#ifndef FXP_DSP_H
#define FXP_DSP_H

#include "../include/fxp_sdk.h"

#ifdef __cplusplus
extern "C" {
#endif

void *fxp_dsp_fft_r2c_init(uint32_t nfft, void *work_buf, size_t *io_bytes);
void  fxp_dsp_fft_r2c_exec(void *cfg, const float *in_real, float *out_cpx);

void  fxp_dsp_vec_mul_f32(float *dst, const float *a, const float *b, size_t n);
void  fxp_dsp_fir_f32(const float *x, const float *taps, float *y, uint32_t n_samp, uint32_t n_taps);
void  fxp_dsp_biquad_f32(const float *x, float *y, size_t n, const float coef[5], float state[2]);
void  fxp_dsp_nco_mix_f32(float *phase_io, float dphi, const float *in, float *out_i, float *out_q, size_t n);
void  fxp_dsp_atan2_vec_f32(const float *q, const float *i, float *angle_out, uint32_t n);
void  fxp_dsp_goertzel_bank_f32(const float *in, size_t n, const float *coeffs, float *pwr_out, size_t n_ch);
void  fxp_dsp_cpx_mag2_db_u8(const float *cpx, uint8_t *out, size_t bins, float scale, float bias);
void  fxp_dsp_lut_blit_i8_to_565(const uint8_t *src_i8, uint16_t *dst_565,
                                 const uint16_t lut256[256], size_t sw, size_t dw);

float fxp_dsp_fast_sinf(float x);
float fxp_dsp_fast_cosf(float x);
float fxp_dsp_fast_log10f(float x);
float fxp_dsp_fast_atan2f(float y, float x);

void  fxp_dsp_bind_table(struct fxp_dsp_ops *dsp);

#ifdef __cplusplus
}
#endif

#endif /* FXP_DSP_H */
