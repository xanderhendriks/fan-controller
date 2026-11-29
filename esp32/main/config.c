#include "config.h"

#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG               = "config";
static const char *NVS_NAMESPACE     = "fan_ctrl";
static const char *NVS_KEY_MQTT_SRV  = "mqtt_server";
static const char *NVS_KEY_MQTT_PORT = "mqtt_port";
static const char *NVS_KEY_MQTT_TOP  = "mqtt_topic";
static const char *NVS_KEY_CAB_TOP   = "cabinet_topic";
static const char *NVS_KEY_INT_TOP   = "intake_topic";
static const char *NVS_KEY_FAN_MODE  = "fan_mode";
static const char *NVS_KEY_MAN_DUTY  = "manual_duty";
static const char *NVS_KEY_MIN_DUTY  = "min_duty";
static const char *NVS_KEY_FS_DUTY   = "failsafe_duty";
static const char *NVS_KEY_TEMP_MIN  = "temp_min";
static const char *NVS_KEY_TEMP_MAX  = "temp_max";
static const char *NVS_KEY_MIN_DELTA = "min_delta";
static const char *NVS_KEY_TEMP_TMO  = "temp_timeout";
static const char *NVS_KEY_PUBLISH_S = "publish_s";
static const char *NVS_KEY_SUP_MIN   = "supply_min_mv";
static const char *NVS_KEY_SUP_MAX   = "supply_max_mv";

static config_data_t s_current_config;

static void config_set_defaults(config_data_t *config)
{
    if (config == NULL)
    {
        return;
    }

    strncpy(config->mqtt_server, "192.168.0.253", CONFIG_MQTT_SERVER_MAX_LEN - 1);
    config->mqtt_server[CONFIG_MQTT_SERVER_MAX_LEN - 1] = '\0';

    strncpy(config->mqtt_topic, "fan_controller", CONFIG_MQTT_TOPIC_MAX_LEN - 1);
    config->mqtt_topic[CONFIG_MQTT_TOPIC_MAX_LEN - 1] = '\0';

    strncpy(config->mqtt_cabinet_topic, "zigbee2mqtt/kitchen/server-cupboard", CONFIG_MQTT_TOPIC_MAX_LEN - 1);
    config->mqtt_cabinet_topic[CONFIG_MQTT_TOPIC_MAX_LEN - 1] = '\0';

    strncpy(config->mqtt_intake_topic, "zigbee2mqtt/kitchen/cavity-above-fridge", CONFIG_MQTT_TOPIC_MAX_LEN - 1);
    config->mqtt_intake_topic[CONFIG_MQTT_TOPIC_MAX_LEN - 1] = '\0';

    config->mqtt_port      = 1883;
    config->fan_mode       = FAN_MODE_AUTO;
    config->manual_duty    = 50;
    config->min_duty       = 20;
    config->failsafe_duty  = 100;
    config->temp_min_c     = 25.0f;
    config->temp_max_c     = 45.0f;
    config->min_delta_c    = 2.0f;
    /* Battery Zigbee sensors report in bursts and then stay quiet for minutes at
     * a time, so this has to be far longer than their nominal interval or the
     * fans drop to the failsafe between every burst. */
    config->temp_timeout_s = 1800;
    config->publish_s      = 10;
    /* ATX tolerance on a 12V rail. A USB PD host that only offers 5V sits far
     * below this, and the sense input saturates around 14.6V. */
    config->supply_min_mv  = 10800;
    config->supply_max_mv  = 13200;
}

static void config_load_u8(nvs_handle_t handle, const char *key, uint8_t *value)
{
    uint8_t   stored = 0;
    esp_err_t err    = nvs_get_u8(handle, key, &stored);
    if (err == ESP_OK)
    {
        *value = stored;
    }
    else if (err != ESP_ERR_NVS_NOT_FOUND)
    {
        ESP_LOGW(TAG, "Failed to read %s from NVS (%s)", key, esp_err_to_name(err));
    }
}

static void config_load_u16(nvs_handle_t handle, const char *key, uint16_t *value)
{
    uint16_t  stored = 0;
    esp_err_t err    = nvs_get_u16(handle, key, &stored);
    if (err == ESP_OK)
    {
        *value = stored;
    }
    else if (err != ESP_ERR_NVS_NOT_FOUND)
    {
        ESP_LOGW(TAG, "Failed to read %s from NVS (%s)", key, esp_err_to_name(err));
    }
}

/* Temperatures are stored as tenths of a degree so NVS only holds integer types */
static void config_load_temperature(nvs_handle_t handle, const char *key, float *value)
{
    int16_t   stored = 0;
    esp_err_t err    = nvs_get_i16(handle, key, &stored);
    if (err == ESP_OK)
    {
        *value = (float) stored / 10.0f;
    }
    else if (err != ESP_ERR_NVS_NOT_FOUND)
    {
        ESP_LOGW(TAG, "Failed to read %s from NVS (%s)", key, esp_err_to_name(err));
    }
}

static void config_load_string(nvs_handle_t handle, const char *key, char *value, size_t max_len)
{
    size_t    len = max_len;
    esp_err_t err = nvs_get_str(handle, key, value, &len);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND)
    {
        ESP_LOGW(TAG, "Failed to read %s from NVS (%s)", key, esp_err_to_name(err));
    }
}

static esp_err_t config_save_str(nvs_handle_t handle, const char *key, const char *value)
{
    esp_err_t err = nvs_set_str(handle, key, value);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to write %s to NVS (%s)", key, esp_err_to_name(err));
    }
    return err;
}

static esp_err_t config_save_u8(nvs_handle_t handle, const char *key, uint8_t value)
{
    esp_err_t err = nvs_set_u8(handle, key, value);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to write %s to NVS (%s)", key, esp_err_to_name(err));
    }
    return err;
}

static esp_err_t config_save_u16(nvs_handle_t handle, const char *key, uint16_t value)
{
    esp_err_t err = nvs_set_u16(handle, key, value);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to write %s to NVS (%s)", key, esp_err_to_name(err));
    }
    return err;
}

static esp_err_t config_save_temperature(nvs_handle_t handle, const char *key, float value)
{
    esp_err_t err = nvs_set_i16(handle, key, (int16_t) (value * 10.0f));
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to write %s to NVS (%s)", key, esp_err_to_name(err));
    }
    return err;
}

esp_err_t config_init(void)
{
    esp_err_t    err;
    nvs_handle_t handle;

    // Set defaults first
    config_set_defaults(&s_current_config);

    // Try to load from NVS
    err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND)
    {
        // No configuration stored yet, use defaults
        ESP_LOGI(TAG, "No configuration found in NVS, using defaults");
        return ESP_OK;
    }
    else if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to open NVS for reading (%s)", esp_err_to_name(err));
        return err;
    }

    config_load_string(handle, NVS_KEY_MQTT_SRV, s_current_config.mqtt_server, CONFIG_MQTT_SERVER_MAX_LEN);
    config_load_string(handle, NVS_KEY_MQTT_TOP, s_current_config.mqtt_topic, CONFIG_MQTT_TOPIC_MAX_LEN);
    config_load_string(handle, NVS_KEY_CAB_TOP, s_current_config.mqtt_cabinet_topic, CONFIG_MQTT_TOPIC_MAX_LEN);
    config_load_string(handle, NVS_KEY_INT_TOP, s_current_config.mqtt_intake_topic, CONFIG_MQTT_TOPIC_MAX_LEN);
    config_load_u16(handle, NVS_KEY_MQTT_PORT, &s_current_config.mqtt_port);
    config_load_u16(handle, NVS_KEY_TEMP_TMO, &s_current_config.temp_timeout_s);
    config_load_u16(handle, NVS_KEY_PUBLISH_S, &s_current_config.publish_s);
    config_load_u16(handle, NVS_KEY_SUP_MIN, &s_current_config.supply_min_mv);
    config_load_u16(handle, NVS_KEY_SUP_MAX, &s_current_config.supply_max_mv);
    config_load_u8(handle, NVS_KEY_MAN_DUTY, &s_current_config.manual_duty);
    config_load_u8(handle, NVS_KEY_MIN_DUTY, &s_current_config.min_duty);
    config_load_u8(handle, NVS_KEY_FS_DUTY, &s_current_config.failsafe_duty);
    config_load_temperature(handle, NVS_KEY_TEMP_MIN, &s_current_config.temp_min_c);
    config_load_temperature(handle, NVS_KEY_TEMP_MAX, &s_current_config.temp_max_c);
    config_load_temperature(handle, NVS_KEY_MIN_DELTA, &s_current_config.min_delta_c);

    uint8_t mode = (uint8_t) s_current_config.fan_mode;
    config_load_u8(handle, NVS_KEY_FAN_MODE, &mode);
    s_current_config.fan_mode = (mode == FAN_MODE_MANUAL) ? FAN_MODE_MANUAL : FAN_MODE_AUTO;

    nvs_close(handle);

    ESP_LOGI(TAG, "Configuration loaded - MQTT server: %s, port: %u, topic: %s", s_current_config.mqtt_server,
             (unsigned) s_current_config.mqtt_port, s_current_config.mqtt_topic);
    ESP_LOGI(TAG, "Cabinet temperature topic: %s", s_current_config.mqtt_cabinet_topic);
    ESP_LOGI(TAG, "Intake temperature topic: %s", s_current_config.mqtt_intake_topic);
    ESP_LOGI(TAG, "Fan mode: %s, manual: %u%%, min: %u%%, failsafe: %u%%, curve: %.1fC..%.1fC",
             s_current_config.fan_mode == FAN_MODE_MANUAL ? "manual" : "auto",
             (unsigned) s_current_config.manual_duty, (unsigned) s_current_config.min_duty,
             (unsigned) s_current_config.failsafe_duty, s_current_config.temp_min_c, s_current_config.temp_max_c);

    return ESP_OK;
}

esp_err_t config_load(config_data_t *config)
{
    if (config == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    memcpy(config, &s_current_config, sizeof(config_data_t));
    return ESP_OK;
}

esp_err_t config_save(const config_data_t *config)
{
    esp_err_t    err;
    nvs_handle_t handle;

    if (config == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to open NVS for writing (%s)", esp_err_to_name(err));
        return err;
    }

    err = config_save_str(handle, NVS_KEY_MQTT_SRV, config->mqtt_server);
    if (err == ESP_OK)
    {
        err = config_save_str(handle, NVS_KEY_MQTT_TOP, config->mqtt_topic);
    }
    if (err == ESP_OK)
    {
        err = config_save_str(handle, NVS_KEY_CAB_TOP, config->mqtt_cabinet_topic);
    }
    if (err == ESP_OK)
    {
        err = config_save_str(handle, NVS_KEY_INT_TOP, config->mqtt_intake_topic);
    }
    if (err == ESP_OK)
    {
        err = config_save_u16(handle, NVS_KEY_MQTT_PORT, config->mqtt_port);
    }
    if (err == ESP_OK)
    {
        err = config_save_u16(handle, NVS_KEY_TEMP_TMO, config->temp_timeout_s);
    }
    if (err == ESP_OK)
    {
        err = config_save_u16(handle, NVS_KEY_PUBLISH_S, config->publish_s);
    }
    if (err == ESP_OK)
    {
        err = config_save_u16(handle, NVS_KEY_SUP_MIN, config->supply_min_mv);
    }
    if (err == ESP_OK)
    {
        err = config_save_u16(handle, NVS_KEY_SUP_MAX, config->supply_max_mv);
    }
    if (err == ESP_OK)
    {
        err = config_save_u8(handle, NVS_KEY_FAN_MODE, (uint8_t) config->fan_mode);
    }
    if (err == ESP_OK)
    {
        err = config_save_u8(handle, NVS_KEY_MAN_DUTY, config->manual_duty);
    }
    if (err == ESP_OK)
    {
        err = config_save_u8(handle, NVS_KEY_MIN_DUTY, config->min_duty);
    }
    if (err == ESP_OK)
    {
        err = config_save_u8(handle, NVS_KEY_FS_DUTY, config->failsafe_duty);
    }
    if (err == ESP_OK)
    {
        err = config_save_temperature(handle, NVS_KEY_TEMP_MIN, config->temp_min_c);
    }
    if (err == ESP_OK)
    {
        err = config_save_temperature(handle, NVS_KEY_TEMP_MAX, config->temp_max_c);
    }
    if (err == ESP_OK)
    {
        err = config_save_temperature(handle, NVS_KEY_MIN_DELTA, config->min_delta_c);
    }

    if (err != ESP_OK)
    {
        nvs_close(handle);
        return err;
    }

    err = nvs_commit(handle);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to commit NVS changes (%s)", esp_err_to_name(err));
        nvs_close(handle);
        return err;
    }

    nvs_close(handle);

    // Update current config
    memcpy(&s_current_config, config, sizeof(config_data_t));

    ESP_LOGI(TAG, "Configuration saved - MQTT server: %s, port: %u, topic: %s", s_current_config.mqtt_server,
             (unsigned) s_current_config.mqtt_port, s_current_config.mqtt_topic);

    return ESP_OK;
}

esp_err_t config_get(config_data_t *config)
{
    return config_load(config);
}

esp_err_t config_reset(void)
{
    config_data_t defaults;
    config_set_defaults(&defaults);
    return config_save(&defaults);
}
