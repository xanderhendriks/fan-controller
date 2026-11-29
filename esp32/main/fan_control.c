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
#include "supply.h"

#define FAN_CONTROL_TASK_PERIOD_MS 500

/* Margin the rail has to move back inside the window before the PWM is released
 * again, so a reading sitting on a threshold does not toggle it every period. */
#define FAN_SUPPLY_HYSTERESIS_MV 300

static const char *TAG = "fan_control";

typedef struct
{
    float   celsius;
    int64_t timestamp_us;
    bool    valid;
} temperature_reading_t;

static fan_pwm_handle_t      s_pwm;
static fan_tach_handle_t     s_tachs[BOARD_FAN_COUNT];
static config_data_t         s_config;
static temperature_reading_t s_readings[FAN_TEMP_COUNT];
static SemaphoreHandle_t     s_lock;

/* +12V rail state, guarded by s_lock */
static uint32_t s_supply_mv;
static bool     s_supply_measured;
static bool     s_supply_ok;
static bool     s_supply_checked;

static void fan_control_task(void *arg);
static void fan_control_update(void);
static bool fan_control_check_supply(const config_data_t *cfg);
static bool fan_control_read(fan_temp_source_t source, float *celsius);
static const char *fan_control_source_name(fan_temp_source_t source);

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

    err = fan_pwm_init(&board_fan_pwm_config, &s_pwm);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to initialize fan PWM (%s)", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "Fan PWM initialized on IO%" PRId32 " at %" PRIu32 "Hz", board_fan_pwm_config.gpio_num,
             board_fan_pwm_config.freq_hz);

    for (uint8_t i = 0; i < BOARD_FAN_COUNT; i++)
    {
        err = fan_tach_init(&board_fan_tach_config[i], &s_tachs[i]);
        if (err != ESP_OK)
        {
            ESP_LOGE(TAG, "Failed to initialize fan %u tachometer (%s)", (unsigned) (i + 1), esp_err_to_name(err));
            return err;
        }

        ESP_LOGI(TAG, "Fan %u tachometer initialized on IO%" PRId32, (unsigned) (i + 1),
                 board_fan_tach_config[i].gpio_num);
    }

    // Drive the fans once before the first task period so they never idle at 0%.
    // That needs supply_init() to have run, or the PWM is held until it has.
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

esp_err_t fan_control_set_duty(uint8_t percent)
{
    config_data_t cfg;

    if (percent > 100)
    {
        return ESP_ERR_INVALID_ARG;
    }

    // Commanding a speed takes the controller out of automatic mode
    if (config_get(&cfg) != ESP_OK)
    {
        return ESP_FAIL;
    }

    cfg.fan_mode    = FAN_MODE_MANUAL;
    cfg.manual_duty = percent;

    esp_err_t err = config_save(&cfg);
    if (err != ESP_OK)
    {
        return err;
    }

    fan_control_apply_config(&cfg);
    return ESP_OK;
}

esp_err_t fan_control_get_duty(uint8_t *percent)
{
    return fan_pwm_get_duty(s_pwm, percent);
}

esp_err_t fan_control_get_rpm(uint8_t index, uint32_t *rpm)
{
    if (index >= BOARD_FAN_COUNT)
    {
        return ESP_ERR_INVALID_ARG;
    }

    return fan_tach_get_rpm(s_tachs[index], rpm);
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

void fan_control_report_temperature(fan_temp_source_t source, float celsius)
{
    if (source >= FAN_TEMP_COUNT)
    {
        return;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_readings[source].celsius      = celsius;
    s_readings[source].timestamp_us = esp_timer_get_time();
    s_readings[source].valid        = true;
    xSemaphoreGive(s_lock);

    ESP_LOGD(TAG, "%s temperature: %.1fC", fan_control_source_name(source), celsius);
}

void fan_control_clear_temperature(fan_temp_source_t source)
{
    bool was_valid;

    if (source >= FAN_TEMP_COUNT)
    {
        return;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    was_valid                = s_readings[source].valid;
    s_readings[source].valid = false;
    xSemaphoreGive(s_lock);

    if (was_valid)
    {
        ESP_LOGW(TAG, "%s temperature no longer available%s", fan_control_source_name(source),
                 source == FAN_TEMP_CABINET ? ", fans on the failsafe duty cycle" : "");
    }

    // Act on it now rather than at the next control period
    fan_control_update();
}

bool fan_control_get_temperature(fan_temp_source_t source, float *celsius)
{
    float value;
    bool  available;

    if (source >= FAN_TEMP_COUNT)
    {
        return false;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    available = fan_control_read(source, &value);
    xSemaphoreGive(s_lock);

    if (available && celsius)
    {
        *celsius = value;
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

/* Append a temperature as a JSON number, or null when the sensor has gone quiet */
static void json_append_temperature(char *out, size_t len, int *written, const char *name, fan_temp_source_t source)
{
    float celsius = 0.0f;

    if (fan_control_get_temperature(source, &celsius))
    {
        json_append(out, len, written, ",\"%s\":%.1f", name, celsius);
    }
    else
    {
        json_append(out, len, written, ",\"%s\":null", name);
    }
}

int fan_control_status_json(char *out, size_t len)
{
    uint8_t duty    = 0;
    int     written = 0;

    if (!out || len == 0)
    {
        return 0;
    }

    fan_control_get_duty(&duty);

    json_append(out, len, &written, "{\"mode\":\"%s\",\"pwm\":%u",
                fan_control_get_mode() == FAN_MODE_MANUAL ? "manual" : "auto", (unsigned) duty);

    json_append_temperature(out, len, &written, "cabinet_c", FAN_TEMP_CABINET);
    json_append_temperature(out, len, &written, "intake_c", FAN_TEMP_INTAKE);

    json_append(out, len, &written, ",\"fans\":[");

    for (uint8_t i = 0; i < BOARD_FAN_COUNT; i++)
    {
        uint32_t rpm = 0;

        if (fan_control_get_rpm(i, &rpm) != ESP_OK)
        {
            continue;
        }

        json_append(out, len, &written, "%s{\"id\":%u,\"rpm\":%" PRIu32 "}", i ? "," : "", (unsigned) (i + 1), rpm);
    }

    json_append(out, len, &written, "]");

    uint32_t supply_mv = 0;
    bool     measured  = false;
    bool     supply_ok = fan_control_get_supply(&supply_mv, &measured);

    if (measured)
    {
        json_append(out, len, &written, ",\"supply_v\":%" PRIu32 ".%02" PRIu32, supply_mv / 1000,
                    (supply_mv % 1000) / 10);
    }
    else
    {
        json_append(out, len, &written, ",\"supply_v\":null");
    }
    json_append(out, len, &written, ",\"supply_ok\":%s}", supply_ok ? "true" : "false");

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
 * Work out the duty cycle the fans should run at and push it to the hardware.
 *
 * In manual mode that is simply the stored setting. In automatic mode the
 * cabinet temperature is mapped linearly onto min_duty..100% between
 * temp_min_c and temp_max_c.
 *
 * The intake sensor then gates that result. The fans can only ever pull the
 * cabinet down towards the air they draw in, so when the cabinet is less than
 * min_delta_c above the intake there is almost nothing to win and the fans drop
 * back to min_duty instead of running up for no benefit. That gate is lifted
 * once the cabinet reaches temp_max_c, where moving whatever air is available
 * matters more than efficiency.
 *
 * Without a usable cabinet reading the fans fall back to failsafe_duty, so a
 * missing or failed cabinet probe never leaves them stopped.
 */
static void fan_control_update(void)
{
    config_data_t cfg;
    float         cabinet = 0.0f;
    float         intake  = 0.0f;
    bool          has_cabinet;
    bool          has_intake;
    uint8_t       duty;
    uint8_t       current = 0;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    cfg         = s_config;
    has_cabinet = fan_control_read(FAN_TEMP_CABINET, &cabinet);
    has_intake  = fan_control_read(FAN_TEMP_INTAKE, &intake);
    xSemaphoreGive(s_lock);

    if (cfg.fan_mode == FAN_MODE_MANUAL)
    {
        duty = cfg.manual_duty;
    }
    else if (!has_cabinet)
    {
        duty = cfg.failsafe_duty;
    }
    else if (cabinet <= cfg.temp_min_c)
    {
        duty = cfg.min_duty;
    }
    else if (cabinet >= cfg.temp_max_c || cfg.temp_max_c <= cfg.temp_min_c)
    {
        duty = 100;
    }
    else
    {
        float span  = cfg.temp_max_c - cfg.temp_min_c;
        float ratio = (cabinet - cfg.temp_min_c) / span;
        duty        = (uint8_t) (cfg.min_duty + ratio * (100.0f - (float) cfg.min_duty) + 0.5f);

        if (has_intake && (cabinet - intake) < cfg.min_delta_c)
        {
            ESP_LOGD(TAG, "Intake at %.1fC is within %.1fC of the cabinet, holding at minimum", intake,
                     cfg.min_delta_c);
            duty = cfg.min_duty;
        }
    }

    if (duty > 100)
    {
        duty = 100;
    }

    // The PWM output is only ever written while the fan rail is a proper 12V
    if (!fan_control_check_supply(&cfg))
    {
        return;
    }

    if (fan_pwm_get_duty(s_pwm, &current) == ESP_OK && current == duty)
    {
        return;
    }

    esp_err_t err = fan_pwm_set_duty(s_pwm, duty);
    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "Failed to set fan PWM to %u%% (%s)", (unsigned) duty, esp_err_to_name(err));
    }
    else
    {
        ESP_LOGI(TAG, "Fan PWM set to %u%%", (unsigned) duty);
    }
}

/*
 * Measure the +12V rail and decide whether the fan PWM may be written.
 *
 * On a USB PD host that only negotiates 5V, or with the fan supply missing,
 * the rail sits well outside the window and the PWM output is left exactly as
 * it is: at power up that is the 0% state fan_pwm_init() configured. Without a
 * reading at all (no ADC) the rail is treated as out of range too.
 */
static bool fan_control_check_supply(const config_data_t *cfg)
{
    supply_reading_t reading;
    bool             measured = supply_read(&reading) == ESP_OK;
    uint32_t         mv       = measured ? reading.supply_mv : 0;
    bool             ok;

    xSemaphoreTake(s_lock, portMAX_DELAY);

    bool     was_ok   = s_supply_ok;
    bool     first    = !s_supply_checked;
    uint32_t lo       = cfg->supply_min_mv;
    uint32_t hi     = cfg->supply_max_mv;

    if (was_ok)
    {
        // Already released: only hold again once clearly outside the window
        lo = lo > FAN_SUPPLY_HYSTERESIS_MV ? lo - FAN_SUPPLY_HYSTERESIS_MV : 0;
        hi += FAN_SUPPLY_HYSTERESIS_MV;
    }

    // A saturated input only says the rail is above ~14.6V, never trust it
    ok = measured && !reading.saturated && mv >= lo && mv <= hi;

    s_supply_mv       = mv;
    s_supply_measured = measured;
    s_supply_ok       = ok;
    s_supply_checked  = true;
    xSemaphoreGive(s_lock);

    // Report every change, and the very first verdict so a held PWM is visible
    if (ok != was_ok || first)
    {
        if (ok)
        {
            ESP_LOGI(TAG, "+12V rail at %" PRIu32 " mV, fan PWM released", mv);
        }
        else if (!measured)
        {
            ESP_LOGW(TAG, "+12V rail cannot be measured, holding the fan PWM");
        }
        else
        {
            ESP_LOGW(TAG, "+12V rail at %" PRIu32 " mV is outside %u..%u mV, holding the fan PWM", mv,
                     (unsigned) cfg->supply_min_mv, (unsigned) cfg->supply_max_mv);
        }
    }

    return ok;
}

bool fan_control_get_supply(uint32_t *mv, bool *measured)
{
    bool ok;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    ok = s_supply_ok;
    if (mv)
    {
        *mv = s_supply_mv;
    }
    if (measured)
    {
        *measured = s_supply_measured;
    }
    xSemaphoreGive(s_lock);

    return ok;
}

static const char *fan_control_source_name(fan_temp_source_t source)
{
    return (source == FAN_TEMP_CABINET) ? "cabinet" : "intake";
}

/* Caller must hold s_lock */
static bool fan_control_read(fan_temp_source_t source, float *celsius)
{
    int64_t now     = esp_timer_get_time();
    int64_t timeout = (int64_t) s_config.temp_timeout_s * 1000000;

    if (!s_readings[source].valid)
    {
        return false;
    }

    if (timeout > 0 && (now - s_readings[source].timestamp_us) > timeout)
    {
        s_readings[source].valid = false;
        ESP_LOGW(TAG, "%s temperature timed out", fan_control_source_name(source));
        return false;
    }

    if (celsius)
    {
        *celsius = s_readings[source].celsius;
    }

    return true;
}
