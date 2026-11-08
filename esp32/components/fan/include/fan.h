#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "driver/ledc.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C"
{
#endif

    /*
     * The fan controller drives every fan from one shared PWM output and reads
     * each fan back on its own tachometer input, so the two are separate
     * objects rather than a single combined fan handle.
     */
    typedef struct fan_pwm_t  *fan_pwm_handle_t;
    typedef struct fan_tach_t *fan_tach_handle_t;

    typedef struct
    {
        int32_t        gpio_num;     /* 4-wire fan PWM control pin */
        ledc_timer_t   timer;        /* LEDC timer used for the PWM output */
        ledc_channel_t channel;      /* LEDC channel used for the PWM output */
        uint32_t       freq_hz;      /* Intel 4-wire fan specification asks for 25kHz */
        bool           inverted;     /* Set when the output stage inverts the control signal */
    } fan_pwm_config_t;

    typedef struct
    {
        int32_t  gpio_num;          /* Tachometer input */
        uint8_t  pulses_per_rev;    /* Pulses per revolution, 2 for a standard PC fan */
        bool     pull_up_enable;    /* Enable the internal pull-up on the tachometer input */
        uint32_t sample_ms;         /* Sampling interval, 0 selects 1000ms */
        uint32_t glitch_filter_ns;  /* Glitch filter width, 0 disables filtering */
    } fan_tach_config_t;

    /**
     * @brief Create the PWM output and start it at 0%.
     *
     * @param config PWM configuration.
     * @param out_handle Receives the created handle.
     * @return ESP_OK on success, error code otherwise.
     */
    esp_err_t fan_pwm_init(const fan_pwm_config_t *config, fan_pwm_handle_t *out_handle);

    /**
     * @brief Release all resources held by the PWM output.
     */
    esp_err_t fan_pwm_deinit(fan_pwm_handle_t handle);

    /**
     * @brief Set the requested fan speed.
     *
     * @param handle PWM handle.
     * @param percent Duty cycle in percent, clamped to 0..100.
     */
    esp_err_t fan_pwm_set_duty(fan_pwm_handle_t handle, uint8_t percent);

    /**
     * @brief Read back the last requested fan speed in percent.
     */
    esp_err_t fan_pwm_get_duty(fan_pwm_handle_t handle, uint8_t *percent);

    /**
     * @brief Create a tachometer input and start sampling it.
     *
     * A periodic timer samples the pulse counter so fan_tach_get_rpm() always
     * returns a fresh value.
     *
     * @param config Tachometer configuration.
     * @param out_handle Receives the created handle.
     * @return ESP_OK on success, error code otherwise.
     */
    esp_err_t fan_tach_init(const fan_tach_config_t *config, fan_tach_handle_t *out_handle);

    /**
     * @brief Release all resources held by a tachometer input.
     */
    esp_err_t fan_tach_deinit(fan_tach_handle_t handle);

    /**
     * @brief Read the measured fan speed in revolutions per minute.
     *
     * Returns 0 when no pulses were counted during the last sampling interval.
     */
    esp_err_t fan_tach_get_rpm(fan_tach_handle_t handle, uint32_t *rpm);

#ifdef __cplusplus
}
#endif
