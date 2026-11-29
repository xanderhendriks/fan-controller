#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define CONFIG_MQTT_SERVER_MAX_LEN 64
#define CONFIG_MQTT_TOPIC_MAX_LEN  128

    typedef enum
    {
        FAN_MODE_AUTO = 0,  /* Fan speed follows the temperature curve */
        FAN_MODE_MANUAL = 1 /* Fan speed is whatever was last commanded */
    } fan_mode_t;

    typedef struct
    {
        char       mqtt_server[CONFIG_MQTT_SERVER_MAX_LEN];
        uint16_t   mqtt_port;
        char       mqtt_topic[CONFIG_MQTT_TOPIC_MAX_LEN];         /* Base topic for status and commands */
        char       mqtt_cabinet_topic[CONFIG_MQTT_TOPIC_MAX_LEN]; /* Where the cabinet probe reading is published */
        char       mqtt_intake_topic[CONFIG_MQTT_TOPIC_MAX_LEN];  /* Where the intake probe reading is published */
        fan_mode_t fan_mode;
        uint8_t    manual_duty;    /* Duty cycle used in manual mode, percent */
        uint8_t    min_duty;       /* Duty cycle at or below temp_min_c, percent */
        uint8_t    failsafe_duty;  /* Duty cycle when no temperature is available, percent */
        float      temp_min_c;     /* Cabinet temperature at which the curve leaves min_duty */
        float      temp_max_c;     /* Cabinet temperature at which the curve reaches 100% */
        float      min_delta_c;    /* Cabinet minus intake below which cooling achieves little */
        uint16_t   temp_timeout_s; /* A temperature older than this is discarded */
        uint16_t   publish_s;      /* MQTT status publish interval in seconds */
        uint16_t   supply_min_mv;  /* +12V rail below this holds the fan PWM untouched */
        uint16_t   supply_max_mv;  /* +12V rail above this holds the fan PWM untouched */
    } config_data_t;

    /**
     * @brief Initialize the configuration module and load settings from NVS
     *
     * @return ESP_OK on success, error code otherwise
     */
    esp_err_t config_init(void);

    /**
     * @brief Load configuration from NVS
     *
     * @param config Pointer to config_data_t structure to fill
     * @return ESP_OK on success, error code otherwise
     */
    esp_err_t config_load(config_data_t *config);

    /**
     * @brief Save configuration to NVS
     *
     * @param config Pointer to config_data_t structure to save
     * @return ESP_OK on success, error code otherwise
     */
    esp_err_t config_save(const config_data_t *config);

    /**
     * @brief Get the currently loaded configuration
     *
     * @param config Pointer to config_data_t structure to fill
     * @return ESP_OK on success, error code otherwise
     */
    esp_err_t config_get(config_data_t *config);

    /**
     * @brief Reset configuration to defaults
     *
     * @return ESP_OK on success, error code otherwise
     */
    esp_err_t config_reset(void);

#ifdef __cplusplus
}
#endif
