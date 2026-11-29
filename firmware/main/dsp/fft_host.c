// Portable radix-2 complex FFT for the desktop tests. On target, fft_esp.c (esp-dsp
// ae32) provides fft_cforward instead and this file is not compiled.
#include "fft_priv.h"

#include <math.h>

void fft_cforward(float *data, int nc)
{
    // Bit-reverse permutation.
    for (unsigned i = 1, j = 0; i < (unsigned)nc; i++) {
        unsigned bit = nc >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            const float tr = data[2 * i], ti = data[2 * i + 1];
            data[2 * i] = data[2 * j]; data[2 * i + 1] = data[2 * j + 1];
            data[2 * j] = tr; data[2 * j + 1] = ti;
        }
    }
    for (int len = 2; len <= nc; len <<= 1) {
        const double ang = -2.0 * 3.14159265358979323846 / len;
        for (int i = 0; i < nc; i += len) {
            for (int j = 0; j < len / 2; j++) {
                const float wr = (float)cos(ang * j), wi = (float)sin(ang * j);
                const int a = 2 * (i + j), b = 2 * (i + j + len / 2);
                const float vr = data[b] * wr - data[b + 1] * wi;
                const float vi = data[b] * wi + data[b + 1] * wr;
                const float ur = data[a], ui = data[a + 1];
                data[a] = ur + vr; data[a + 1] = ui + vi;
                data[b] = ur - vr; data[b + 1] = ui - vi;
            }
        }
    }
}
