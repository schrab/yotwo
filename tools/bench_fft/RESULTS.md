On-target FFT benchmark — Yoto Player Gen 2, ESP32-D0WD chip revision v1.0 (the slow case), app built with ESP-IDF v5.5.6 + esp-dsp 1.4.0 at 240 MHz.

```
free internal: 271584
n=2048 nc=1024 ae32 661 us, ansi 828 us
  K=4 D=1: hop 91 us, stereo est 22.8% of one core
  K=4 D=2: hop 91 us, stereo est 17.1% of one core
  K=4 D=4: hop 91 us, stereo est 14.2% of one core
  K=8 D=1: hop 181 us, stereo est 45.5% of one core
  K=8 D=2: hop 181 us, stereo est 34.2% of one core
  K=8 D=4: hop 181 us, stereo est 28.5% of one core
n=4096 nc=2048 ae32 1424 us, ansi 1787 us
  K=4 D=1: hop 91 us, stereo est 24.5% of one core
  K=4 D=2: hop 91 us, stereo est 18.4% of one core
  K=4 D=4: hop 91 us, stereo est 15.3% of one core
  K=8 D=1: hop 181 us, stereo est 49.1% of one core
  K=8 D=2: hop 181 us, stereo est 36.8% of one core
  K=8 D=4: hop 181 us, stereo est 30.7% of one core
n=8192 nc=4096 ae32 3054 us, ansi 3839 us
  K=4 D=1: hop 91 us, stereo est 26.3% of one core
  K=4 D=2: hop 91 us, stereo est 19.7% of one core
  K=4 D=4: hop 91 us, stereo est 16.4% of one core
  K=8 D=1: hop 181 us, stereo est 52.6% of one core
  K=8 D=2: hop 181 us, stereo est 39.5% of one core
  K=8 D=4: hop 181 us, stereo est 32.9% of one core
bench done
```

Gate: the spec requires stereo < 50% of one core at N=4096 / K=8 / D=4 — measured 30.7%, so the gate passes and **n=4096 / K=8 / decimation D=4 becomes the default**.
