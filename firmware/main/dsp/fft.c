#include "fft.h"
#include "fft_priv.h"

#include <math.h>
#include <stdlib.h>
#include "mem.h"

static int s_n;
static float *s_tw;   // n/2-1 pairs (cos, sin) of e^{+2 pi i k / n}, k = 1..n/2-1 (index k-1);
                      // the conjugate twiddle, so both directions read W[k] = (wr, -wi) and
                      // W[k]^{-1} = (wr, wi) straight off the table with no inline negation

int fft_init(int n)
{
    if (n < 2048 || n > 8192 || (n & (n - 1)) != 0) return -1;
    fft_deinit();
#ifdef ESP_PLATFORM
    if (fft_backend_init_tables(n / 2) != 0) return -1;
#endif
    s_n = n;
    s_tw = dsp_malloc_internal((size_t)(n / 2 - 1) * 2 * sizeof(float));
    if (!s_tw) { s_n = 0; return -1; }
    for (int k = 1; k < n / 2; k++) {
        // +2 pi k / n: the butterflies below form W[k] = (wr, -wi) = e^{-2 pi i k / n}.
        // With the e^{-2 pi i k / n} table the split would apply the conjugated twiddle
        // and the spectrum would not be the true DFT (roundtrip still holds, so only
        // the sine's empty mirror bin catches it).
        const double a = 2.0 * 3.14159265358979323846 * k / n;
        s_tw[2 * (k - 1)] = (float)cos(a);
        s_tw[2 * (k - 1) + 1] = (float)sin(a);
    }
    return 0;
}

int fft_ready(int n) { return s_n == n; }

void fft_deinit(void)
{
#ifdef ESP_PLATFORM
    fft_backend_deinit_tables();
#endif
    dsp_free(s_tw);
    s_tw = NULL;
    s_n = 0;
}

#ifndef ESP_PLATFORM
const char *fft_backend(void) { return "ansi"; }   // fft_esp.c overrides on target
#endif

void fft_cinverse(float *data, int nc)
{
    // Unnormalised inverse = conj ∘ forward ∘ conj.
    for (int k = 0; k < nc; k++) data[2 * k + 1] = -data[2 * k + 1];
    fft_cforward(data, nc);
    for (int k = 0; k < nc; k++) data[2 * k + 1] = -data[2 * k + 1];
}

void fft_forward(float *buf, int n)
{
    if (n != s_n) return;
    const int nc = n / 2;
    // The caller hands us n floats already packed: even samples in the re slots, odd
    // samples in the im slots (ps.c fills it that way). X = E + W·O with E/O the spectra
    // of the even/odd sequences, W[k] = e^{-2 pi i k / n}; E and O are read off the
    // n/2-complex transform Z as half-sum / half-difference with conj(Z[nc-k]).
    fft_cforward(buf, nc);
    const float dc = buf[0] + buf[1], nyq = buf[0] - buf[1];   // X[0], X[nc]
    // k and k2 = nc-k share their two slots: transform each pair once, lowest first.
    for (int k = 1; k <= nc / 2; k++) {
        const int k2 = nc - k;
        const float ar = buf[2 * k], ai = buf[2 * k + 1];
        const float br = buf[2 * k2], bi = buf[2 * k2 + 1];  // k2 == k reads Z[k] itself
        const float wr = s_tw[2 * (k - 1)], wi = s_tw[2 * (k - 1) + 1];  // W[k] = (wr, -wi)
        const float x0r = 0.5f * (ar + br), x0i = 0.5f * (ai - bi);      // E[k]
        const float dr = 0.5f * (ar - br), di = 0.5f * (ai + bi);        // Z[k]-conj(Z[k2]) = 2(dr + i·di)
        // O[k] = -i(dr + i·di) = (di, -dr);
        // X[k] = E[k] + W[k]·O[k] = E[k] + (wr, -wi)·(di, -dr).
        buf[2 * k] = x0r + wr * di - wi * dr;
        buf[2 * k + 1] = x0i - wr * dr - wi * di;
        if (k2 != k) {
            // X[k2] = conj(X[n-k2]): E[k2] = conj(E[k]), O[k2] = conj(O[k]),
            // W[k2] = -conj(W[k]); equivalently the formulas below.
            buf[2 * k2] = x0r - wr * di + wi * dr;
            buf[2 * k2 + 1] = -x0i - wr * dr - wi * di;
        }
    }
    buf[0] = dc;
    buf[1] = nyq;
}

void fft_inverse(float *buf, int n)
{
    if (n != s_n) return;
    const int nc = n / 2;
    const float dc = buf[0], nyq = buf[1];
    // Z[k] = E[k] + i·O[k] with E[k] = (X[k] + conj(X[k2]))/2 and
    // O[k] = W[k]^{-1}·(X[k] - conj(X[k2]))/2 = e^{+i a k}(dr + i·di).
    for (int k = 1; k <= nc / 2; k++) {
        const int k2 = nc - k;
        const float ar = buf[2 * k], ai = buf[2 * k + 1];
        const float br = buf[2 * k2], bi = buf[2 * k2 + 1];  // k2 == k reads X[k] itself
        const float wr = s_tw[2 * (k - 1)], wi = s_tw[2 * (k - 1) + 1];
        const float x0r = 0.5f * (ar + br), x0i = 0.5f * (ai - bi);      // E[k]
        const float dr = 0.5f * (ar - br), di = 0.5f * (ai + bi);        // X[k]-conj(X[k2]) = 2(dr + i·di)
        const float o1r = wr * dr - wi * di, o1i = wr * di + wi * dr;    // O[k] = (wr, wi)·(dr, di)
        buf[2 * k] = x0r - o1i;      // Z[k] = E[k] + i·O[k]
        buf[2 * k + 1] = x0i + o1r;
        if (k2 != k) {
            // Z[k2] = conj(E[k]) + i·conj(O[k]) (E and O are spectra of real sequences).
            buf[2 * k2] = x0r + o1i;
            buf[2 * k2 + 1] = o1r - x0i;
        }
    }
    // Z[0] = E[0] + i·O[0] with E[0] = (dc + nyq)/2, O[0] = (dc - nyq)/2.
    buf[0] = 0.5f * (dc + nyq);
    buf[1] = 0.5f * (dc - nyq);
    fft_cinverse(buf, nc);       // unnormalised: even samples land in re, odd in im
    const float s = 1.0f / nc;   // the split's factor 2, divided by n for identity: 2/n = 1/nc
    for (int k = 0; k < nc; k++) {
        buf[2 * k] *= s;
        buf[2 * k + 1] *= s;
    }
}
