#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "fan_control.h"

#ifdef __cplusplus
extern "C"
{
#endif

    /**
     * @brief Start polling the wired DS18B20 probes described by board.h.
     *
     * Each probe sits on its own 1-Wire bus, so the connector a probe is plugged
     * into decides which sensor it stands in for. A probe can be plugged in or
     * pulled out at any time: missing probes are looked for again every
     * WIRED_TEMP_RESCAN_MS, and a probe that stops answering is dropped after a
     * few failed reads.
     *
     * Readings go to fan_control_report_temperature() and are the only source
     * of temperature: the MQTT client publishes them, it does not read any.
     *
     * @return ESP_OK on success, error code otherwise.
     */
    esp_err_t wired_temp_init(void);

    /**
     * @brief Whether a wired probe is currently answering for a sensor.
     *
     * @param source Which sensor to ask about.
     * @return true while a probe for @p source is present and reading.
     */
    bool wired_temp_is_present(fan_temp_source_t source);

#ifdef __cplusplus
}
#endif
