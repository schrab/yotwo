#pragma once
// Audio features for the visualiser: loudness, a 16-band log spectrum and a spectral
// centroid, extracted from the paulstretch engine's analysis magnitudes (which are
// already computed — no extra FFT anywhere). Unnormalised: the viz plan decides scaling.
#define FEAT_BANDS 16

typedef struct {
    float rms, peak;
    float bands[FEAT_BANDS];  // mean power per band, 30 Hz .. 14 kHz, log spaced
    float centroid;           // 0..1 across the band range
} feat_t;

void feat_extract(const float *mags, int nbins, float bin_hz, feat_t *out);
float feat_rms(const float *s, int n);
float feat_peak(const float *s, int n);
