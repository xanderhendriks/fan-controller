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

    /*
     * The controller works from two sensors with different jobs: one inside the
     * cabinet, which is the temperature being regulated, and one in the air the
     * fans draw in, which is the coldest the cabinet could ever be driven to.
     */
    typedef enum
    {
        FAN_TEMP_CABINET = 0,
        FAN_TEMP_INTAKE  = 1,
        FAN_TEMP_COUNT
    } fan_temp_source_t;

    /**
     * @brief Create the PWM output and tachometers described by board.h and
     *        start the control task.
     *
     * @return ESP_OK on success, error code otherwise.
     */
    esp_err_t fan_control_init(void);

    /**
     * @brief Number of fans this board reads back.
     */
    uint8_t fan_control_get_fan_count(void);

    /**
     * @brief Command a fan speed and switch to manual mode.
     *
     * All fans share a single PWM output, so this drives every fan. The duty
     * cycle is stored in the configuration so it survives a reboot.
     *
     * @param percent Duty cycle in percent, 0..100.
     * @return ESP_OK on success, ESP_ERR_INVALID_ARG for a duty cycle out of range.
     */
    esp_err_t fan_control_set_duty(uint8_t percent);

    /**
     * @brief Read the duty cycle the fans are currently being driven with.
     */
    esp_err_t fan_control_get_duty(uint8_t *percent);

    /**
     * @brief Read the measured speed of one fan in revolutions per minute.
     *
     * @param index Fan index, 0 based.
     * @param rpm Receives the speed.
     */
    esp_err_t fan_control_get_rpm(uint8_t index, uint32_t *rpm);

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
     * @param source Which of the two sensors the reading came from.
     * @param celsius Temperature in degrees Celsius.
     */
    void fan_control_report_temperature(fan_temp_source_t source, float celsius);

    /**
     * @brief Forget the reading of a sensor that is no longer there.
     *
     * Called when a probe stops answering, so its last value is not shown or
     * acted on until the timeout runs out. A cabinet without a reading puts the
     * fans on the failsafe duty cycle straight away.
     *
     * @param source Which sensor went away.
     */
    void fan_control_clear_temperature(fan_temp_source_t source);

    /**
     * @brief Read the last temperature from one of the sensors.
     *
     * @param source Which sensor to read.
     * @param celsius Receives the temperature, untouched when none is available.
     * @return true when a reading within the configured timeout is available.
     */
    bool fan_control_get_temperature(fan_temp_source_t source, float *celsius);

    /**
     * @brief Re-read the configuration and apply it to the running control loop.
     */
    void fan_control_apply_config(const config_data_t *cfg);

    /**
     * @brief Last +12V rail verdict of the control loop.
     *
     * The fan PWM is only written while this returns true.
     *
     * @param mv Receives the last measured rail voltage in millivolts, may be NULL.
     * @param measured Receives whether that measurement succeeded, may be NULL.
     * @return true when the rail is inside the configured window.
     */
    bool fan_control_get_supply(uint32_t *mv, bool *measured);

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
