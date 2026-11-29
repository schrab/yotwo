#!/usr/bin/env python3
# Generates the golden reference for the paulstretch engine test: an 8-second stereo
# test signal and the output of a numpy implementation of the same algorithm
# (Hann analysis + synthesis, K-fold overlap-add, random phases, stretch S).
# Writes plain float32 binaries (interleaved stereo): in_stereo.f32, ref_out.f32.
import numpy as np
import os

N, K, S, FS = 4096, 8, 8, 22050
SECONDS = 8
here = os.path.dirname(os.path.abspath(__file__))
rng = np.random.default_rng(1234)

t = np.arange(FS * SECONDS) / FS
# A structured signal: two tones, a slow sweep, and an amplitude envelope.
lfo = 0.5 + 0.5 * np.sin(2 * np.pi * 0.2 * t)
x = (0.3 * np.sin(2 * np.pi * 110 * t) + 0.25 * np.sin(2 * np.pi * 220.5 * t)
     + 0.2 * np.sin(2 * np.pi * (400 + 300 * t / SECONDS) * t) + 0.15 * rng.standard_normal(len(t)))
x *= lfo
stereo = np.stack([x, np.roll(x, 200)], axis=1).astype(np.float32)
stereo.tofile(os.path.join(here, "testdata", "in_stereo.f32"))

w = 0.5 - 0.5 * np.cos(2 * np.pi * np.arange(N) / N)
hop = N // K
# brief-verbatim had a 1-D ola, which cannot add the stereo (N, 2) synthesis frame;
# the OLA accumulator is per-channel, so it is (N, 2) like everything else here.
ola = np.zeros((N, 2))
out = []
pos = 0.0
total = len(stereo) - N
while pos + N < total:
    frame = stereo[int(pos):int(pos) + N] * w[:, None]
    spec = np.fft.rfft(frame, axis=0)
    mag = np.abs(spec)                                    # (N/2+1, 2)
    phases = np.exp(2j * np.pi * rng.random(mag.shape))
    # deviation from the brief's single w, controller ruling R33: the C engine
    # synthesises with the window squared (ps.c: fftbuf[i] *= win[i] * win[i] * 8/(3k)),
    # so the reference must window the same way or the golden test compares cousins;
    # w**2 is the COLA constant the engine's 8/(3k) gain normalises to unity.
    y = np.fft.irfft(mag * phases, n=N, axis=0) * w[:, None] ** 2 * (8 / (3 * K))
    ola += y
    out.append(ola[:hop].copy())
    ola = np.concatenate([ola[hop:], np.zeros((hop, 2))])
    pos += N / (K * S)
out = np.concatenate(out).astype(np.float32)
out.tofile(os.path.join(here, "testdata", "ref_out.f32"))
print(f"wrote in_stereo.f32 ({len(stereo)} frames) and ref_out.f32 ({len(out)} frames)")
