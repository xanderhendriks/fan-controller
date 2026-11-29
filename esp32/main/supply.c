#include "supply.h"

#include "board.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

/* Conversions averaged per reading */
#define SUPPLY_SAMPLES 16

/* 12dB attenuation covers roughly 0..3.1V at the pin */
#define SUPPLY_ATTEN ADC_ATTEN_DB_12

/* Nominal full scale, only used when the chip carries no calibration */
#define SUPPLY_NOMINAL_FULL_SCALE_MV 3100

static const char *TAG = "supply";

static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t         s_cali;
static adc_channel_t             s_channel;
static SemaphoreHandle_t         s_lock;

esp_err_t supply_init(void)
{
    adc_unit_t unit;
    esp_err_t  err;

    err = adc_oneshot_io_to_channel(BOARD_12V_SENSE_GPIO, &unit, &s_channel);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "IO%d has no ADC channel", BOARD_12V_SENSE_GPIO);
        return err;
    }

    s_lock = xSemaphoreCreateMutex();
    if (!s_lock)
    {
        return ESP_ERR_NO_MEM;
    }

    adc_oneshot_unit_init_cfg_t unit_config = {
        .unit_id = unit,
    };
    err = adc_oneshot_new_unit(&unit_config, &s_adc);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to create ADC unit (%s)", esp_err_to_name(err));
        return err;
    }

    adc_oneshot_chan_cfg_t chan_config = {
        .atten    = SUPPLY_ATTEN,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    err = adc_oneshot_config_channel(s_adc, s_channel, &chan_config);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to configure ADC channel (%s)", esp_err_to_name(err));
        return err;
    }

#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t cali_config = {
        .unit_id  = unit,
        .chan     = s_channel,
        .atten    = SUPPLY_ATTEN,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    if (adc_cali_create_scheme_curve_fitting(&cali_config, &s_cali) != ESP_OK)
    {
        s_cali = NULL;
    }
#endif

    if (!s_cali)
    {
        ESP_LOGW(TAG, "No ADC calibration on this chip, +12V readings use the nominal scale");
    }

    ESP_LOGI(TAG, "+12V sense on IO%d (ADC%d channel %d), divider %d/%d", BOARD_12V_SENSE_GPIO, (int) unit + 1,
             (int) s_channel, BOARD_12V_SENSE_R_TOP_OHM, BOARD_12V_SENSE_R_BOTTOM_OHM);
    return ESP_OK;
}

esp_err_t supply_read(supply_reading_t *out)
{
    int       sum = 0;
    int       pin_mv;
    esp_err_t err = ESP_OK;

    if (!out)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (!s_adc)
    {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < SUPPLY_SAMPLES && err == ESP_OK; i++)
    {
        int raw = 0;
        err     = adc_oneshot_read(s_adc, s_channel, &raw);
        sum += raw;
    }
    xSemaphoreGive(s_lock);

    if (err != ESP_OK)
    {
        return err;
    }

    out->raw        = (sum + SUPPLY_SAMPLES / 2) / SUPPLY_SAMPLES;
    out->saturated  = out->raw >= 4095 - 8;
    out->calibrated = s_cali != NULL;

    if (!s_cali || adc_cali_raw_to_voltage(s_cali, out->raw, &pin_mv) != ESP_OK)
    {
        out->calibrated = false;
        pin_mv          = out->raw * SUPPLY_NOMINAL_FULL_SCALE_MV / 4095;
    }

    out->pin_mv = (uint32_t) pin_mv;

    /* Undo the divider: Vsupply = Vpin * (Rtop + Rbottom) / Rbottom */
    out->supply_mv = (uint32_t) (((uint64_t) out->pin_mv *
                                  (BOARD_12V_SENSE_R_TOP_OHM + BOARD_12V_SENSE_R_BOTTOM_OHM) +
                                  BOARD_12V_SENSE_R_BOTTOM_OHM / 2) /
                                 BOARD_12V_SENSE_R_BOTTOM_OHM);

    return ESP_OK;
}
