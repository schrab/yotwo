# The DSP module: board layer, the two-knob status UI, and dsp/ (added by Task 4).
# abspresso/ and its network stack are gone; the device is a generative-audio module.
# fft_host.c is the desktop fft_cforward backend; on target fft_esp.c (esp-dsp ae32)
# provides it instead, so the host file is excluded from the firmware build.
idf_component_register(SRC_DIRS "." "dsp" "hardware" "ui"
                       EXCLUDE_SRCS "dsp/fft_host.c"
                       INCLUDE_DIRS "." "dsp" "hardware" "ui")
