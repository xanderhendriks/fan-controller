#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* Number of distinct temperature sources that can be tracked at the same time */
#define FAN_CONTROL_MAX_SOURCES 8

    typedef struct
    {
        uint8_t  duty;     /* Requested duty cycle in percent */
        uint32_t rpm;      /* Measured speed in revolutions per minute */
        bool     has_tach; /* False when this fan has no tachometer wired */
    } fan_status_t;

    /**
     * @brief Create the fans described by board.h and start the control task.
     *
     * @return ESP_OK on success, error code otherwise.
     */
    esp_err_t fan_control_init(void);

    /**
     * @brief Number of fans this build drives.
     */
    uint8_t fan_control_get_fan_count(void);

    /**
     * @brief Command a fan speed and switch to manual mode.
     *
     * The duty cycle is stored in the configuration so it survives a reboot.
     *
     * @param index Fan index, 0 based.
     * @param percent Duty cycle in percent, 0..100.
     * @return ESP_OK on success, ESP_ERR_INVALID_ARG for an unknown fan or duty cycle.
     */
    esp_err_t fan_control_set_duty(uint8_t index, uint8_t percent);

    /**
     * @brief Read the duty cycle a fan is currently being driven with.
     */
    esp_err_t fan_control_get_duty(uint8_t index, uint8_t *percent);

    /**
     * @brief Read the measured speed of a fan in revolutions per minute.
     */
    esp_err_t fan_control_get_rpm(uint8_t index, uint32_t *rpm);

    /**
     * @brief Read duty cycle and speed of a fan in one go.
     */
    esp_err_t fan_control_get_status(uint8_t index, fan_status_t *status);

    /**
     * @brief Select automatic (temperature driven) or manual fan control.
     */
    esp_err_t fan_control_set_mode(fan_mode_t mode);

    /**
     * @brief Read the active control mode.
     */
    fan_mode_t fan_control_get_mode(void);

    /**
     * @brief Feed a temperature reading into the controller.
     *
     * Readings are tracked per source so several sensors can be subscribed to at
     * once. The control loop drives the fans from the highest reading that is
     * still within the configured timeout.
     *
     * @param source Identifier of the sensor, normally the MQTT topic it arrived on.
     * @param celsius Temperature in degrees Celsius.
     */
    void fan_control_report_temperature(const char *source, float celsius);

    /**
     * @brief Read the temperature the control loop is acting on.
     *
     * @param celsius Receives the temperature, untouched when none is available.
     * @return true when a reading within the timeout is available.
     */
    bool fan_control_get_temperature(float *celsius);

    /**
     * @brief Re-read the configuration and apply it to the running control loop.
     */
    void fan_control_apply_config(const config_data_t *cfg);

    /**
     * @brief Render the full controller state as a JSON object.
     *
     * @param out Destination buffer.
     * @param len Size of @p out in bytes.
     * @return Number of bytes that would have been written, as snprintf reports it.
     */
    int fan_control_status_json(char *out, size_t len);

#ifdef __cplusplus
}
#endif
