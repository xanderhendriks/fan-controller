#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "driver/ledc.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C"
{
#endif

    typedef struct fan_t *fan_handle_t;

    typedef struct
    {
        int32_t        pwm_gpio_num;         /* 4-wire fan PWM control pin */
        int32_t        tach_gpio_num;        /* Tachometer input, negative when unused */
        ledc_timer_t   pwm_timer;            /* LEDC timer used for the PWM output */
        ledc_channel_t pwm_channel;          /* LEDC channel used for the PWM output */
        uint32_t       pwm_freq_hz;          /* Intel 4-wire fan specification asks for 25kHz */
        bool           pwm_inverted;         /* Set when the output stage inverts the control signal */
        uint8_t        tach_pulses_per_rev;  /* Pulses per revolution, 2 for a standard PC fan */
        bool           tach_pull_up_enable;  /* Enable the internal pull-up on the tachometer input */
        uint32_t       tach_sample_ms;       /* Tachometer sampling interval, 0 selects 1000ms */
        uint32_t       tach_glitch_filter_ns; /* Glitch filter width, 0 disables filtering */
    } fan_config_t;

    /**
     * @brief Create a fan instance and start its PWM output and tachometer sampling.
     *
     * The PWM output starts at 0%. When a tachometer pin is configured a periodic
     * timer samples the pulse counter so fan_get_rpm() always returns a fresh value.
     *
     * @param config Fan configuration.
     * @param out_handle Receives the created handle.
     * @return ESP_OK on success, error code otherwise.
     */
    esp_err_t fan_init(const fan_config_t *config, fan_handle_t *out_handle);

    /**
     * @brief Release all resources held by a fan instance.
     */
    esp_err_t fan_deinit(fan_handle_t handle);

    /**
     * @brief Set the requested fan speed.
     *
     * @param handle Fan handle.
     * @param percent Duty cycle in percent, clamped to 0..100.
     */
    esp_err_t fan_set_duty(fan_handle_t handle, uint8_t percent);

    /**
     * @brief Read back the last requested fan speed in percent.
     */
    esp_err_t fan_get_duty(fan_handle_t handle, uint8_t *percent);

    /**
     * @brief Read the measured fan speed in revolutions per minute.
     *
     * Returns 0 when no tachometer is configured or no pulses were counted during
     * the last sampling interval.
     */
    esp_err_t fan_get_rpm(fan_handle_t handle, uint32_t *rpm);

    /**
     * @brief Report whether the instance has a tachometer input configured.
     */
    bool fan_has_tach(fan_handle_t handle);

#ifdef __cplusplus
}
#endif
