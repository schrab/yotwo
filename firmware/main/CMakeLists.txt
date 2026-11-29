# The DSP module: board layer, the two-knob status UI, and dsp/ (added by Task 4).
# abspresso/ and its network stack are gone; the device is a generative-audio module.
idf_component_register(SRC_DIRS "." "dsp" "hardware" "ui"
                       INCLUDE_DIRS "." "dsp" "hardware" "ui")
