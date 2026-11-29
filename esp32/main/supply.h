#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C"
{
#endif

    typedef struct
    {
        uint32_t pin_mv;    /* Voltage at the ADC pin, after the divider */
        uint32_t supply_mv; /* +12V rail, scaled back up through the divider */
        int      raw;       /* Averaged raw ADC reading */
        bool     saturated; /* The pin is at the top of the ADC range, the rail may be higher */
        bool     calibrated; /* pin_mv comes from the eFuse calibration, not the nominal scale */
    } supply_reading_t;

    /**
     * @brief Set up the ADC on the +12V_SENSE input described by board.h.
     *
     * @return ESP_OK on success, error code otherwise.
     */
    esp_err_t supply_init(void);

    /**
     * @brief Measure the +12V rail.
     *
     * Averages several conversions to ride out ADC noise.
     *
     * @param out Receives the reading.
     * @return ESP_OK on success, ESP_ERR_INVALID_STATE before supply_init().
     */
    esp_err_t supply_read(supply_reading_t *out);

#ifdef __cplusplus
}
#endif
