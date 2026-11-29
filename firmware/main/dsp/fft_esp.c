// esp-dsp ae32 backend. The composite in fft.c (packing, twiddles, split) is shared;
// only the complex kernel and the table lifetime differ.
#include "fft_priv.h"
#include "fft.h"

#include "esp_err.h"
#include "esp_log.h"
#include "dsps_fft2r.h"

static const char *TAG = "fft";

static int s_max_nc;

int fft_backend_init_tables(int max_nc)
{
    const esp_err_t e = dsps_fft2r_init_fc32(NULL, max_nc);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "esp-dsp init failed: %s", esp_err_to_name(e));
        return -1;
    }
    s_max_nc = max_nc;
    return 0;
}

void fft_backend_deinit_tables(void)
{
    if (s_max_nc) dsps_fft2r_deinit_fc32();
    s_max_nc = 0;
}

const char *fft_backend(void) { return "esp-dsp"; }

void fft_cforward(float *data, int nc)
{
    dsps_fft2r_fc32_ae32(data, nc);
    dsps_bit_rev_fc32_ansi(data, nc);
}
