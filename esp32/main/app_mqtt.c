#include "app_mqtt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "config.h"
#include "esp_log.h"
#include "fan_control.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mqtt_client.h"

#define MQTT_STATUS_JSON_MAX_LEN 512
#define MQTT_TOPIC_BUF_LEN       (CONFIG_MQTT_TOPIC_MAX_LEN + 32)

static const char *TAG = "mqtt_client";

static char s_topic_status[MQTT_TOPIC_BUF_LEN];
static char s_topic_available[MQTT_TOPIC_BUF_LEN];
static char s_topic_pwm_set[MQTT_TOPIC_BUF_LEN];
static char s_topic_mode_set[MQTT_TOPIC_BUF_LEN];

#define MQTT_WORKER_STACK_SIZE 4096

/*
 * The client handle is shared between the worker that (re)creates it, the
 * periodic status publisher and anyone calling mqtt_publish_status(). It is
 * only ever read or swapped while holding s_client_lock, and the lock is never
 * held across esp_mqtt_client_stop(), which waits for the MQTT task to exit and
 * would otherwise deadlock against an event handler that publishes.
 */
static SemaphoreHandle_t        s_client_lock;
static esp_mqtt_client_handle_t s_client;

/*
 * Restarting the client blocks until the MQTT task has exited, which can take
 * as long as a network timeout. That must never happen on the HTTP server or
 * event loop task, so callers only record the wanted configuration in
 * s_requested_cfg and wake the worker, which does the restart on its own stack.
 */
static SemaphoreHandle_t s_request_lock;
static config_data_t     s_requested_cfg;
static bool              s_start_requested;
static TaskHandle_t      s_worker_task;

/* Owned by the worker; the event handler reads it while that client runs */
static config_data_t s_cfg_cached;

static void mqtt_event_handler(void *handler_args, esp_event_base_t base, int32_t event_id, void *event_data);
static void mqtt_worker_task(void *arg);
static void mqtt_restart_client(void);
static void mqtt_publish_task(void *arg);
static void publish_status_on(esp_mqtt_client_handle_t client);
static void publish_temperatures_on(esp_mqtt_client_handle_t client);
static void mqtt_publish_temperatures(void);
static bool mqtt_settings_differ(const config_data_t *a, const config_data_t *b);
static bool mqtt_init_once(void);
static void handle_pwm_set_message(esp_mqtt_client_handle_t client, const char *data, int data_len);
static void handle_mode_set_message(esp_mqtt_client_handle_t client, const char *data, int data_len);
static bool topic_matches(const char *pattern, const char *topic, int topic_len);

static bool mqtt_init_once(void)
{
    if (s_worker_task)
    {
        return true;
    }

    s_client_lock  = xSemaphoreCreateMutex();
    s_request_lock = xSemaphoreCreateMutex();
    if (!s_client_lock || !s_request_lock)
    {
        ESP_LOGE(TAG, "Failed to create MQTT locks");
        return false;
    }

    if (xTaskCreate(mqtt_worker_task, "mqtt_worker", MQTT_WORKER_STACK_SIZE, NULL, 4, &s_worker_task) != pdPASS)
    {
        ESP_LOGE(TAG, "Failed to start MQTT worker task");
        s_worker_task = NULL;
        return false;
    }

    if (xTaskCreate(mqtt_publish_task, "mqtt_publish", 4096, NULL, 4, NULL) != pdPASS)
    {
        ESP_LOGW(TAG, "Failed to start status publish task");
    }

    return true;
}

void mqtt_client_start(void)
{
    // Called from the event loop task on every new IP address
    if (s_start_requested || !mqtt_init_once())
    {
        return;
    }

    xSemaphoreTake(s_request_lock, portMAX_DELAY);
    // Loaded straight into the static copy: the event loop task's stack is too
    // small to hold a config_data_t of its own.
    esp_err_t err = config_get(&s_requested_cfg);
    if (err == ESP_OK)
    {
        s_start_requested = true;
    }
    xSemaphoreGive(s_request_lock);

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to load MQTT config");
        return;
    }

    xTaskNotifyGive(s_worker_task);
}

void mqtt_client_apply_config(const config_data_t *cfg)
{
    if (!cfg || !mqtt_init_once())
    {
        return;
    }

    xSemaphoreTake(s_request_lock, portMAX_DELAY);
    // Fan curve and duty settings do not concern the broker connection, so
    // saving those must not tear the connection down.
    bool restart = !s_start_requested || mqtt_settings_differ(&s_requested_cfg, cfg);
    if (restart)
    {
        s_requested_cfg   = *cfg;
        s_start_requested = true;
    }
    xSemaphoreGive(s_request_lock);

    if (restart)
    {
        ESP_LOGI(TAG, "MQTT settings changed, restarting client");
        xTaskNotifyGive(s_worker_task);
    }
}

static bool mqtt_settings_differ(const config_data_t *a, const config_data_t *b)
{
    return a->mqtt_port != b->mqtt_port || strcmp(a->mqtt_server, b->mqtt_server) != 0 ||
           strcmp(a->mqtt_topic, b->mqtt_topic) != 0 || strcmp(a->mqtt_cabinet_topic, b->mqtt_cabinet_topic) != 0 ||
           strcmp(a->mqtt_intake_topic, b->mqtt_intake_topic) != 0;
}

static void mqtt_worker_task(void *arg)
{
    (void) arg;

    while (true)
    {
        // Several requests arriving during one restart collapse into a single pass
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        mqtt_restart_client();
    }
}

static void mqtt_restart_client(void)
{
    // Detach the old client first so nobody publishes on it while it is torn down
    xSemaphoreTake(s_client_lock, portMAX_DELAY);
    esp_mqtt_client_handle_t old = s_client;
    s_client                     = NULL;
    xSemaphoreGive(s_client_lock);

    if (old)
    {
        esp_mqtt_client_stop(old);
        esp_mqtt_client_destroy(old);
    }

    // The old client's task has exited, so its event handler no longer reads this
    xSemaphoreTake(s_request_lock, portMAX_DELAY);
    s_cfg_cached = s_requested_cfg;
    xSemaphoreGive(s_request_lock);

    snprintf(s_topic_status, sizeof(s_topic_status), "%s/status", s_cfg_cached.mqtt_topic);
    snprintf(s_topic_available, sizeof(s_topic_available), "%s/available", s_cfg_cached.mqtt_topic);
    snprintf(s_topic_pwm_set, sizeof(s_topic_pwm_set), "%s/pwm/set", s_cfg_cached.mqtt_topic);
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

    esp_mqtt_client_handle_t client = esp_mqtt_client_init(&cfg_cli);
    if (!client)
    {
        ESP_LOGE(TAG, "Failed to init MQTT client");
        return;
    }

    esp_mqtt_client_register_event(client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);

    if (esp_mqtt_client_start(client) != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to start MQTT client");
        esp_mqtt_client_destroy(client);
        return;
    }

    xSemaphoreTake(s_client_lock, portMAX_DELAY);
    s_client = client;
    xSemaphoreGive(s_client_lock);

    ESP_LOGI(TAG, "MQTT client started against %s", uri);
}

/*
 * Publish on a client the caller knows to be alive. The MQTT event handler uses
 * this with its own client: taking s_client_lock there is unnecessary and
 * could stall the MQTT task behind a publish from another task.
 */
static void publish_status_on(esp_mqtt_client_handle_t client)
{
    char payload[MQTT_STATUS_JSON_MAX_LEN];

    fan_control_status_json(payload, sizeof(payload));
    esp_mqtt_client_publish(client, s_topic_status, payload, 0, 1, 1);
}

/*
 * The wired probes on the board replaced the Zigbee sensors that used to sit in
 * the cabinet and the fridge cavity, so their readings go out on those sensors'
 * topics in the same shape zigbee2mqtt used: a JSON object with "temperature".
 * Anything that consumed the old sensors keeps working unchanged. A probe that
 * is missing or has timed out publishes nothing rather than a stale value.
 */
static void publish_temperature_on(esp_mqtt_client_handle_t client, fan_temp_source_t source, const char *topic)
{
    float celsius;
    char  payload[32];

    if (!topic[0] || !fan_control_get_temperature(source, &celsius))
    {
        return;
    }

    snprintf(payload, sizeof(payload), "{\"temperature\":%.1f}", celsius);
    esp_mqtt_client_publish(client, topic, payload, 0, 0, 0);
}

static void publish_temperatures_on(esp_mqtt_client_handle_t client)
{
    publish_temperature_on(client, FAN_TEMP_CABINET, s_cfg_cached.mqtt_cabinet_topic);
    publish_temperature_on(client, FAN_TEMP_INTAKE, s_cfg_cached.mqtt_intake_topic);
}

void mqtt_publish_status(void)
{
    if (!s_client_lock)
    {
        return;
    }

    // Held across the publish so the worker cannot destroy the client under us
    xSemaphoreTake(s_client_lock, portMAX_DELAY);
    if (s_client)
    {
        publish_status_on(s_client);
    }
    xSemaphoreGive(s_client_lock);
}

static void mqtt_publish_temperatures(void)
{
    if (!s_client_lock)
    {
        return;
    }

    xSemaphoreTake(s_client_lock, portMAX_DELAY);
    if (s_client)
    {
        publish_temperatures_on(s_client);
    }
    xSemaphoreGive(s_client_lock);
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
            esp_mqtt_client_subscribe(event->client, s_topic_pwm_set, 1);
            esp_mqtt_client_subscribe(event->client, s_topic_mode_set, 1);
            ESP_LOGI(TAG, "Publishing cabinet temperature to %s and intake temperature to %s",
                     s_cfg_cached.mqtt_cabinet_topic, s_cfg_cached.mqtt_intake_topic);
            publish_status_on(event->client);
            publish_temperatures_on(event->client);
            break;
        case MQTT_EVENT_DISCONNECTED:
            ESP_LOGW(TAG, "Disconnected");
            break;
        case MQTT_EVENT_DATA:
            ESP_LOGD(TAG, "Data received on %.*s: %.*s", event->topic_len, event->topic, event->data_len, event->data);
            if (topic_matches(s_topic_mode_set, event->topic, event->topic_len))
            {
                handle_mode_set_message(event->client, event->data, event->data_len);
            }
            else if (topic_matches(s_topic_pwm_set, event->topic, event->topic_len))
            {
                handle_pwm_set_message(event->client, event->data, event->data_len);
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

/*
 * Speed commands arrive on <base>/pwm/set. Both fans are driven from one
 * shared PWM output, so a command always applies to all of them.
 */
static void handle_pwm_set_message(esp_mqtt_client_handle_t client, const char *data, int data_len)
{
    char payload[16];
    int  copy_len = data_len < (int) sizeof(payload) - 1 ? data_len : (int) sizeof(payload) - 1;

    memcpy(payload, data, copy_len);
    payload[copy_len] = '\0';

    if (strcasecmp(payload, "auto") == 0)
    {
        fan_control_set_mode(FAN_MODE_AUTO);
        ESP_LOGI(TAG, "Switched to automatic control");
        publish_status_on(client);
        return;
    }

    char         *endptr = NULL;
    unsigned long duty   = strtoul(payload, &endptr, 10);
    if (endptr == payload || duty > 100)
    {
        ESP_LOGW(TAG, "Invalid duty cycle: %s", payload);
        return;
    }

    if (fan_control_set_duty((uint8_t) duty) == ESP_OK)
    {
        ESP_LOGI(TAG, "Fans commanded to %lu%%", duty);
        publish_status_on(client);
    }
}

static void handle_mode_set_message(esp_mqtt_client_handle_t client, const char *data, int data_len)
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
    publish_status_on(client);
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
        mqtt_publish_temperatures();
    }
}
