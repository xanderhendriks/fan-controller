#include "fan_control.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "board.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "fan.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define FAN_CONTROL_TASK_PERIOD_MS 500
#define FAN_CONTROL_SOURCE_MAX_LEN 64

static const char *TAG = "fan_control";

typedef struct
{
    char     source[FAN_CONTROL_SOURCE_MAX_LEN];
    float    celsius;
    int64_t  timestamp_us;
    bool     valid;
} temperature_source_t;

static fan_handle_t         s_fans[BOARD_FAN_COUNT];
static config_data_t        s_config;
static temperature_source_t s_sources[FAN_CONTROL_MAX_SOURCES];
static SemaphoreHandle_t    s_lock;

/*
 * Manual duty cycle per fan. The configuration only stores a single value,
 * which seeds every fan at boot, so that fans can still be driven apart from
 * the console or MQTT while the controller is running.
 */
static uint8_t s_manual_duty[BOARD_FAN_COUNT];

static void fan_control_task(void *arg);
static void fan_control_update(void);
static bool fan_control_hottest(float *celsius);

esp_err_t fan_control_init(void)
{
    esp_err_t err;

    s_lock = xSemaphoreCreateMutex();
    if (!s_lock)
    {
        return ESP_ERR_NO_MEM;
    }

    err = config_get(&s_config);
    if (err != ESP_OK)
    {
        return err;
    }

    for (uint8_t i = 0; i < BOARD_FAN_COUNT; i++)
    {
        s_manual_duty[i] = s_config.manual_duty;

        err = fan_init(&board_fan_config[i], &s_fans[i]);
        if (err != ESP_OK)
        {
            ESP_LOGE(TAG, "Failed to initialize fan %u (%s)", (unsigned) (i + 1), esp_err_to_name(err));
            return err;
        }

        ESP_LOGI(TAG, "Fan %u initialized: PWM on IO%" PRId32 ", tachometer on IO%" PRId32, (unsigned) (i + 1),
                 board_fan_config[i].pwm_gpio_num, board_fan_config[i].tach_gpio_num);
    }

    // Drive the fans once before the first task period so they never idle at 0%
    fan_control_update();

    if (xTaskCreate(fan_control_task, "fan_control", 4096, NULL, 5, NULL) != pdPASS)
    {
        ESP_LOGE(TAG, "Failed to start fan control task");
        return ESP_FAIL;
    }

    return ESP_OK;
}

uint8_t fan_control_get_fan_count(void)
{
    return BOARD_FAN_COUNT;
}

esp_err_t fan_control_set_duty(uint8_t index, uint8_t percent)
{
    config_data_t cfg;

    if (index >= BOARD_FAN_COUNT || percent > 100)
    {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_manual_duty[index] = percent;
    xSemaphoreGive(s_lock);

    // Commanding a speed takes the controller out of automatic mode. Only the
    // mode is persisted, the speed itself stays a runtime override.
    if (config_get(&cfg) == ESP_OK && cfg.fan_mode != FAN_MODE_MANUAL)
    {
        cfg.fan_mode = FAN_MODE_MANUAL;
        config_save(&cfg);

        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_config.fan_mode = FAN_MODE_MANUAL;
        xSemaphoreGive(s_lock);
    }

    fan_control_update();
    return ESP_OK;
}

esp_err_t fan_control_get_duty(uint8_t index, uint8_t *percent)
{
    if (index >= BOARD_FAN_COUNT)
    {
        return ESP_ERR_INVALID_ARG;
    }

    return fan_get_duty(s_fans[index], percent);
}

esp_err_t fan_control_get_rpm(uint8_t index, uint32_t *rpm)
{
    if (index >= BOARD_FAN_COUNT)
    {
        return ESP_ERR_INVALID_ARG;
    }

    return fan_get_rpm(s_fans[index], rpm);
}

esp_err_t fan_control_get_status(uint8_t index, fan_status_t *status)
{
    esp_err_t err;

    if (index >= BOARD_FAN_COUNT || !status)
    {
        return ESP_ERR_INVALID_ARG;
    }

    err = fan_get_duty(s_fans[index], &status->duty);
    if (err != ESP_OK)
    {
        return err;
    }

    err = fan_get_rpm(s_fans[index], &status->rpm);
    if (err != ESP_OK)
    {
        return err;
    }

    status->has_tach = fan_has_tach(s_fans[index]);
    return ESP_OK;
}

esp_err_t fan_control_set_mode(fan_mode_t mode)
{
    config_data_t cfg;

    if (mode != FAN_MODE_AUTO && mode != FAN_MODE_MANUAL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (config_get(&cfg) != ESP_OK)
    {
        return ESP_FAIL;
    }

    cfg.fan_mode = mode;

    esp_err_t err = config_save(&cfg);
    if (err != ESP_OK)
    {
        return err;
    }

    fan_control_apply_config(&cfg);
    return ESP_OK;
}

fan_mode_t fan_control_get_mode(void)
{
    fan_mode_t mode;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    mode = s_config.fan_mode;
    xSemaphoreGive(s_lock);

    return mode;
}

void fan_control_report_temperature(const char *source, float celsius)
{
    int free_slot = -1;

    if (!source)
    {
        return;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    for (int i = 0; i < FAN_CONTROL_MAX_SOURCES; i++)
    {
        if (s_sources[i].valid && strncmp(s_sources[i].source, source, FAN_CONTROL_SOURCE_MAX_LEN) == 0)
        {
            free_slot = i;
            break;
        }
        if (!s_sources[i].valid && free_slot < 0)
        {
            free_slot = i;
        }
    }

    if (free_slot < 0)
    {
        // All slots taken by other sensors, replace the one we heard from least recently
        int64_t oldest = INT64_MAX;
        for (int i = 0; i < FAN_CONTROL_MAX_SOURCES; i++)
        {
            if (s_sources[i].timestamp_us < oldest)
            {
                oldest    = s_sources[i].timestamp_us;
                free_slot = i;
            }
        }
    }

    strncpy(s_sources[free_slot].source, source, FAN_CONTROL_SOURCE_MAX_LEN - 1);
    s_sources[free_slot].source[FAN_CONTROL_SOURCE_MAX_LEN - 1] = '\0';
    s_sources[free_slot].celsius                                = celsius;
    s_sources[free_slot].timestamp_us                           = esp_timer_get_time();
    s_sources[free_slot].valid                                  = true;

    xSemaphoreGive(s_lock);

    ESP_LOGD(TAG, "Temperature from %s: %.1fC", source, celsius);
}

bool fan_control_get_temperature(float *celsius)
{
    float hottest;
    bool  available;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    available = fan_control_hottest(&hottest);
    xSemaphoreGive(s_lock);

    if (available && celsius)
    {
        *celsius = hottest;
    }

    return available;
}

void fan_control_apply_config(const config_data_t *cfg)
{
    if (!cfg)
    {
        return;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    // Editing the configured manual speed re-seeds the per fan runtime overrides
    if (cfg->manual_duty != s_config.manual_duty)
    {
        for (uint8_t i = 0; i < BOARD_FAN_COUNT; i++)
        {
            s_manual_duty[i] = cfg->manual_duty;
        }
    }
    s_config = *cfg;
    xSemaphoreGive(s_lock);

    fan_control_update();
}

/*
 * snprintf style append that keeps track of the total length the caller would
 * have needed, while never writing past the end of the destination buffer.
 */
static void json_append(char *out, size_t len, int *written, const char *fmt, ...)
{
    va_list args;
    size_t  room  = 0;
    char   *start = out;

    if (*written < (int) len)
    {
        room = len - (size_t) *written;
        start += *written;
    }
    else
    {
        start = NULL;
    }

    va_start(args, fmt);
    *written += vsnprintf(start, room, fmt, args);
    va_end(args);
}

int fan_control_status_json(char *out, size_t len)
{
    float   temperature = 0.0f;
    bool    has_temp    = fan_control_get_temperature(&temperature);
    int     written     = 0;
    uint8_t count       = fan_control_get_fan_count();

    if (!out || len == 0)
    {
        return 0;
    }

    json_append(out, len, &written, "{\"mode\":\"%s\",\"temperature\":",
                fan_control_get_mode() == FAN_MODE_MANUAL ? "manual" : "auto");

    if (has_temp)
    {
        json_append(out, len, &written, "%.1f", temperature);
    }
    else
    {
        json_append(out, len, &written, "null");
    }

    json_append(out, len, &written, ",\"fans\":[");

    for (uint8_t i = 0; i < count; i++)
    {
        fan_status_t status = {0};
        if (fan_control_get_status(i, &status) != ESP_OK)
        {
            continue;
        }

        json_append(out, len, &written, "%s{\"id\":%u,\"pwm\":%u,\"rpm\":", i ? "," : "", (unsigned) (i + 1),
                    (unsigned) status.duty);

        if (status.has_tach)
        {
            json_append(out, len, &written, "%" PRIu32 "}", status.rpm);
        }
        else
        {
            json_append(out, len, &written, "null}");
        }
    }

    json_append(out, len, &written, "]}");

    return written;
}

static void fan_control_task(void *arg)
{
    (void) arg;

    while (true)
    {
        vTaskDelay(pdMS_TO_TICKS(FAN_CONTROL_TASK_PERIOD_MS));
        fan_control_update();
    }
}

/*
 * Work out the duty cycle every fan should run at and push it to the hardware.
 *
 * In manual mode that is simply the stored setting. In automatic mode the
 * temperature is mapped linearly onto min_duty..100% between temp_min_c and
 * temp_max_c. Without a usable temperature the fans fall back to failsafe_duty
 * so a broken sensor or broker never leaves the fans stopped.
 */
static void fan_control_update(void)
{
    config_data_t cfg;
    float         temperature = 0.0f;
    bool          has_temp;
    uint8_t       manual[BOARD_FAN_COUNT];
    uint8_t       curve_duty;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    cfg      = s_config;
    has_temp = fan_control_hottest(&temperature);
    memcpy(manual, s_manual_duty, sizeof(manual));
    xSemaphoreGive(s_lock);

    if (!has_temp)
    {
        curve_duty = cfg.failsafe_duty;
    }
    else if (temperature <= cfg.temp_min_c)
    {
        curve_duty = cfg.min_duty;
    }
    else if (temperature >= cfg.temp_max_c || cfg.temp_max_c <= cfg.temp_min_c)
    {
        curve_duty = 100;
    }
    else
    {
        float span  = cfg.temp_max_c - cfg.temp_min_c;
        float ratio = (temperature - cfg.temp_min_c) / span;
        curve_duty  = (uint8_t) (cfg.min_duty + ratio * (100.0f - (float) cfg.min_duty) + 0.5f);
    }

    for (uint8_t i = 0; i < BOARD_FAN_COUNT; i++)
    {
        uint8_t duty    = (cfg.fan_mode == FAN_MODE_MANUAL) ? manual[i] : curve_duty;
        uint8_t current = 0;

        if (!s_fans[i])
        {
            continue;
        }

        if (duty > 100)
        {
            duty = 100;
        }

        if (fan_get_duty(s_fans[i], &current) == ESP_OK && current == duty)
        {
            continue;
        }

        esp_err_t err = fan_set_duty(s_fans[i], duty);
        if (err != ESP_OK)
        {
            ESP_LOGW(TAG, "Failed to set fan %u to %u%% (%s)", (unsigned) (i + 1), (unsigned) duty,
                     esp_err_to_name(err));
        }
        else
        {
            ESP_LOGI(TAG, "Fan %u set to %u%%", (unsigned) (i + 1), (unsigned) duty);
        }
    }
}

/* Caller must hold s_lock */
static bool fan_control_hottest(float *celsius)
{
    int64_t now     = esp_timer_get_time();
    int64_t timeout = (int64_t) s_config.temp_timeout_s * 1000000;
    bool    found   = false;
    float   hottest = 0.0f;

    for (int i = 0; i < FAN_CONTROL_MAX_SOURCES; i++)
    {
        if (!s_sources[i].valid)
        {
            continue;
        }

        if (timeout > 0 && (now - s_sources[i].timestamp_us) > timeout)
        {
            s_sources[i].valid = false;
            ESP_LOGW(TAG, "Temperature from %s timed out", s_sources[i].source);
            continue;
        }

        if (!found || s_sources[i].celsius > hottest)
        {
            hottest = s_sources[i].celsius;
            found   = true;
        }
    }

    if (found && celsius)
    {
        *celsius = hottest;
    }

    return found;
}
