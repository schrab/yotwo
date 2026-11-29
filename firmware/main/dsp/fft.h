#pragma once
// Real FFT of n samples (n a power of two, 2048..8192), in place, with the Nyquist bin
// packed into slot 1 — the kissfft layout:
//   slot 0        DC (real)
//   slot 1        Nyquist (real)
//   slots 2k,2k+1 bin k for 1 <= k <= n/2-1 (re, im)
// fft_forward leaves the unnormalised spectrum; fft_inverse scales by 1/n, so
// inverse(forward(x)) is x again. Backends: esp-dsp ae32 on target, portable C on the
// desktop. Lifetime is a global singleton — one size live at a time; the audio pipeline
// owns it, engines only ask fft_ready().
int fft_init(int n);
int fft_ready(int n);
void fft_deinit(void);
void fft_forward(float *buf, int n);
void fft_inverse(float *buf, int n);
const char *fft_backend(void);
