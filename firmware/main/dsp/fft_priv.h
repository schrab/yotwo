#pragma once
// Backend primitives. fft.c builds the real FFT on top of fft_cforward; fft_host.c and
// fft_esp.c provide that one function (and, on target, the table hooks).
void fft_cforward(float *data, int nc);          // unnormalised, interleaved re/im, in place
void fft_cinverse(float *data, int nc);          // ditto, defined once in fft.c via conjugation
#ifdef ESP_PLATFORM
int fft_backend_init_tables(int max_nc);         // esp-dsp's global twiddle tables
void fft_backend_deinit_tables(void);
#endif
