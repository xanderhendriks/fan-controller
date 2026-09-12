#include "app_mqtt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cJSON.h"
#include "config.h"
#include "esp_log.h"
#include "fan_control.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mqtt_client.h"

#define MQTT_STATUS_JSON_MAX_LEN 512
#define MQTT_TOPIC_BUF_LEN       (CONFIG_MQTT_TOPIC_MAX_LEN + 32)

static const char *TAG = "mqtt_client";

static char s_topic_status[MQTT_TOPIC_BUF_LEN];
static char s_topic_available[MQTT_TOPIC_BUF_LEN];
static char s_topic_fan_set[MQTT_TOPIC_BUF_LEN];
static char s_topic_mode_set[MQTT_TOPIC_BUF_LEN];

static esp_mqtt_client_handle_t s_client;
static bool                     s_started;
static bool                     s_publish_task_started;
static config_data_t            s_cfg_cached;

static void mqtt_event_handler(void *handler_args, esp_event_base_t base, int32_t event_id, void *event_data);
static void mqtt_publish_task(void *arg);
static void handle_temperature_message(const char *topic, int topic_len, const char *data, int data_len);
static void handle_fan_set_message(const char *topic, int topic_len, const char *data, int data_len);
static void handle_mode_set_message(const char *data, int data_len);
static bool parse_temperature(const char *payload, float *celsius);
static bool topic_matches(const char *pattern, const char *topic, int topic_len);

void mqtt_client_start(void)
{
    config_data_t cfg;

    if (s_started)
    {
        return;
    }

    if (config_get(&cfg) != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to load MQTT config");
        return;
    }

    mqtt_client_apply_config(&cfg);
}

void mqtt_client_apply_config(const config_data_t *cfg)
{
    if (!cfg)
    {
        return;
    }

    if (s_client)
    {
        esp_mqtt_client_stop(s_client);
        esp_mqtt_client_destroy(s_client);
        s_client = NULL;
    }
    s_started = false;

    s_cfg_cached = *cfg;

    snprintf(s_topic_status, sizeof(s_topic_status), "%s/status", s_cfg_cached.mqtt_topic);
    snprintf(s_topic_available, sizeof(s_topic_available), "%s/available", s_cfg_cached.mqtt_topic);
    snprintf(s_topic_fan_set, sizeof(s_topic_fan_set), "%s/fan/+/set", s_cfg_cached.mqtt_topic);
    snprintf(s_topic_mode_set, sizeof(s_topic_mode_set), "%s/mode/set", s_cfg_cached.mqtt_topic);

    char uri[96];
    snprintf(uri, sizeof(uri), "mqtt://%s:%u", s_cfg_cached.mqtt_server, (unsigned) s_cfg_cached.mqtt_port);

    esp_mqtt_client_config_t cfg_cli = {
        .broker.address.uri             = uri,
        .session.last_will.topic        = s_topic_available,
        .session.last_will.msg          = "offline",
        .session.last_will.qos          = 1,
        .session.last_will.retain       = 1,
    };

    s_client = esp_mqtt_client_init(&cfg_cli);
    if (!s_client)
    {
        ESP_LOGE(TAG, "Failed to init MQTT client");
        return;
    }

    esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);

    if (esp_mqtt_client_start(s_client) != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to start MQTT client");
        return;
    }

    s_started = true;
    ESP_LOGI(TAG, "MQTT client started against %s", uri);

    if (!s_publish_task_started)
    {
        if (xTaskCreate(mqtt_publish_task, "mqtt_publish", 4096, NULL, 4, NULL) == pdPASS)
        {
            s_publish_task_started = true;
        }
        else
        {
            ESP_LOGW(TAG, "Failed to start status publish task");
        }
    }
}

void mqtt_publish_status(void)
{
    char payload[MQTT_STATUS_JSON_MAX_LEN];

    if (!s_client)
    {
        return;
    }

    fan_control_status_json(payload, sizeof(payload));
    esp_mqtt_client_publish(s_client, s_topic_status, payload, 0, 1, 1);
}

static void mqtt_event_handler(void *handler_args, esp_event_base_t base, int32_t event_id, void *event_data)
{
    (void) handler_args;
    (void) base;

    esp_mqtt_event_handle_t event = (esp_mqtt_event_handle_t) event_data;

    switch (event_id)
    {
        case MQTT_EVENT_CONNECTED:
            ESP_LOGI(TAG, "Connected");
            esp_mqtt_client_publish(event->client, s_topic_available, "online", 0, 1, 1);
            esp_mqtt_client_subscribe(event->client, s_cfg_cached.mqtt_temp_topic, 0);
            esp_mqtt_client_subscribe(event->client, s_topic_fan_set, 1);
            esp_mqtt_client_subscribe(event->client, s_topic_mode_set, 1);
            ESP_LOGI(TAG, "Subscribed to temperatures on %s", s_cfg_cached.mqtt_temp_topic);
            mqtt_publish_status();
            break;
        case MQTT_EVENT_DISCONNECTED:
            ESP_LOGW(TAG, "Disconnected");
            break;
        case MQTT_EVENT_DATA:
            ESP_LOGD(TAG, "Data received on %.*s: %.*s", event->topic_len, event->topic, event->data_len, event->data);
            if (topic_matches(s_topic_mode_set, event->topic, event->topic_len))
            {
                handle_mode_set_message(event->data, event->data_len);
            }
            else if (topic_matches(s_topic_fan_set, event->topic, event->topic_len))
            {
                handle_fan_set_message(event->topic, event->topic_len, event->data, event->data_len);
            }
            else if (topic_matches(s_cfg_cached.mqtt_temp_topic, event->topic, event->topic_len))
            {
                handle_temperature_message(event->topic, event->topic_len, event->data, event->data_len);
            }
            break;
        default:
            break;
    }
}

/*
 * Match an MQTT topic against a subscription filter, honouring the + and #
 * wildcards. The broker only delivers messages we subscribed to, but several
 * subscriptions are active at once so each message still has to be attributed.
 */
static bool topic_matches(const char *pattern, const char *topic, int topic_len)
{
    int p = 0;
    int t = 0;

    if (!pattern || !topic)
    {
        return false;
    }

    while (pattern[p] != '\0' && t < topic_len)
    {
        if (pattern[p] == '#')
        {
            return true;
        }

        if (pattern[p] == '+')
        {
            // Single level wildcard, skip to the end of this topic level
            while (t < topic_len && topic[t] != '/')
            {
                t++;
            }
            p++;
            continue;
        }

        if (pattern[p] != topic[t])
        {
            return false;
        }

        p++;
        t++;
    }

    return pattern[p] == '\0' && t == topic_len;
}

static void handle_temperature_message(const char *topic, int topic_len, const char *data, int data_len)
{
    char source[64];
    char payload[64];
    int  copy_len;

    copy_len = topic_len < (int) sizeof(source) - 1 ? topic_len : (int) sizeof(source) - 1;
    memcpy(source, topic, copy_len);
    source[copy_len] = '\0';

    copy_len = data_len < (int) sizeof(payload) - 1 ? data_len : (int) sizeof(payload) - 1;
    memcpy(payload, data, copy_len);
    payload[copy_len] = '\0';

    float celsius = 0.0f;
    if (!parse_temperature(payload, &celsius))
    {
        ESP_LOGW(TAG, "Unparsable temperature on %s: %s", source, payload);
        return;
    }

    ESP_LOGI(TAG, "Temperature %.1fC from %s", celsius, source);
    fan_control_report_temperature(source, celsius);
}

/*
 * Accept either a bare number or a JSON object carrying the reading under one
 * of the field names commonly used by Home Assistant, Tasmota and ESPHome.
 */
static bool parse_temperature(const char *payload, float *celsius)
{
    static const char *fields[] = {"temperature", "temp", "value", "Temperature"};

    char *endptr = NULL;
    float value  = strtof(payload, &endptr);
    if (endptr != payload)
    {
        *celsius = value;
        return true;
    }

    cJSON *json = cJSON_Parse(payload);
    if (!json)
    {
        return false;
    }

    bool parsed = false;
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++)
    {
        cJSON *item = cJSON_GetObjectItem(json, fields[i]);
        if (item && cJSON_IsNumber(item))
        {
            *celsius = (float) item->valuedouble;
            parsed   = true;
            break;
        }
    }

    cJSON_Delete(json);
    return parsed;
}

/*
 * Commands arrive on <base>/fan/<index>/set where <index> is 1 based to match
 * the FAN1 and FAN2 designators on the schematic.
 */
static void handle_fan_set_message(const char *topic, int topic_len, const char *data, int data_len)
{
    char topic_str[MQTT_TOPIC_BUF_LEN];
    char payload[16];
    int  copy_len;

    copy_len = topic_len < (int) sizeof(topic_str) - 1 ? topic_len : (int) sizeof(topic_str) - 1;
    memcpy(topic_str, topic, copy_len);
    topic_str[copy_len] = '\0';

    copy_len = data_len < (int) sizeof(payload) - 1 ? data_len : (int) sizeof(payload) - 1;
    memcpy(payload, data, copy_len);
    payload[copy_len] = '\0';

    const char *fan_segment = strstr(topic_str, "/fan/");
    if (!fan_segment)
    {
        return;
    }

    char         *endptr = NULL;
    unsigned long index  = strtoul(fan_segment + 5, &endptr, 10);
    if (endptr == fan_segment + 5 || index < 1 || index > fan_control_get_fan_count())
    {
        ESP_LOGW(TAG, "Command for unknown fan on %s", topic_str);
        return;
    }

    if (strcasecmp(payload, "auto") == 0)
    {
        fan_control_set_mode(FAN_MODE_AUTO);
        ESP_LOGI(TAG, "Switched to automatic control");
        return;
    }

    endptr             = NULL;
    unsigned long duty = strtoul(payload, &endptr, 10);
    if (endptr == payload || duty > 100)
    {
        ESP_LOGW(TAG, "Invalid duty cycle for fan %lu: %s", index, payload);
        return;
    }

    if (fan_control_set_duty((uint8_t) (index - 1), (uint8_t) duty) == ESP_OK)
    {
        ESP_LOGI(TAG, "Fan %lu commanded to %lu%%", index, duty);
        mqtt_publish_status();
    }
}

static void handle_mode_set_message(const char *data, int data_len)
{
    char payload[16];
    int  copy_len = data_len < (int) sizeof(payload) - 1 ? data_len : (int) sizeof(payload) - 1;

    memcpy(payload, data, copy_len);
    payload[copy_len] = '\0';

    if (strcasecmp(payload, "auto") == 0)
    {
        fan_control_set_mode(FAN_MODE_AUTO);
    }
    else if (strcasecmp(payload, "manual") == 0)
    {
        fan_control_set_mode(FAN_MODE_MANUAL);
    }
    else
    {
        ESP_LOGW(TAG, "Unknown mode: %s", payload);
        return;
    }

    ESP_LOGI(TAG, "Control mode set to %s", payload);
    mqtt_publish_status();
}

static void mqtt_publish_task(void *arg)
{
    (void) arg;

    while (true)
    {
        config_data_t cfg;
        uint16_t      interval = 10;

        if (config_get(&cfg) == ESP_OK && cfg.publish_s > 0)
        {
            interval = cfg.publish_s;
        }

        vTaskDelay(pdMS_TO_TICKS((uint32_t) interval * 1000u));
        mqtt_publish_status();
    }
}
