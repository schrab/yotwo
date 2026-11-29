#include "features.h"

#include <math.h>

#define F_LO 30.0f
#define F_HI 14000.0f

void feat_extract(const float *mags, int nbins, float bin_hz, feat_t *out)
{
    for (int b = 0; b < FEAT_BANDS; b++) out->bands[b] = 0;
    out->centroid = 0;
    if (bin_hz <= 0 || nbins < 2) return;
    float power[FEAT_BANDS] = { 0 };
    float centre_sum = 0, centre_w = 0;
    for (int k = 1; k < nbins - 1; k++) {   // DC (slot 0) and Nyquist (slot 1) stay out
        const float re = mags[2 * k], im = mags[2 * k + 1];
        const float p = re * re + im * im;
        const float f = k * bin_hz;
        if (f < F_LO || f >= F_HI) continue;
        int b = (int)(FEAT_BANDS * logf(f / F_LO) / logf(F_HI / F_LO));
        if (b < 0) b = 0;
        if (b >= FEAT_BANDS) b = FEAT_BANDS - 1;
        power[b] += p;
        centre_sum += (float)k * p;
        centre_w += p;
    }
    for (int b = 0; b < FEAT_BANDS; b++) {
        const float lo = F_LO * powf(F_HI / F_LO, (float)b / FEAT_BANDS);
        const float hi = F_LO * powf(F_HI / F_LO, (float)(b + 1) / FEAT_BANDS);
        const int bins = (int)((hi - lo) / bin_hz) + 1;
        out->bands[b] = power[b] / (bins > 0 ? bins : 1);
    }
    if (centre_w > 0) {
        const float f_c = (centre_sum / centre_w) * bin_hz;
        out->centroid = logf(f_c / F_LO) / logf(F_HI / F_LO);
    }
}

float feat_rms(const float *s, int n)
{
    if (n <= 0) return 0;
    float sum = 0;
    for (int i = 0; i < n; i++) sum += s[i] * s[i];
    return sqrtf(sum / n);
}

float feat_peak(const float *s, int n)
{
    float peak = 0;
    for (int i = 0; i < n; i++) if (fabsf(s[i]) > peak) peak = fabsf(s[i]);
    return peak;
}
