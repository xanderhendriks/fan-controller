#include "wired_temp.h"

#include <inttypes.h>
#include <stdatomic.h>

#include "board.h"
#include "ds18b20.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "onewire_bus.h"
#include "onewire_cmd.h"
#include "onewire_device.h"

/* Time between the start of two measurements */
#define WIRED_TEMP_PERIOD_MS 5000

/* A 12-bit conversion takes up to 750ms */
#define WIRED_TEMP_CONVERSION_MS 800

/* How often an empty connector is searched for a probe */
#define WIRED_TEMP_RESCAN_MS 30000

/* Consecutive failed reads after which a probe counts as unplugged */
#define WIRED_TEMP_MAX_FAILURES 3

/* DS18B20 measuring range */
#define WIRED_TEMP_MIN_C (-55.0f)
#define WIRED_TEMP_MAX_C 125.0f

/* Value the scratchpad holds after power-up, before any conversion has run */
#define WIRED_TEMP_POWER_ON_C 85.0f

static const char *TAG = "wired_temp";

typedef struct
{
    fan_temp_source_t        source;
    int                      gpio_num;
    const char              *name;
    onewire_bus_handle_t     bus;
    ds18b20_device_handle_t  probe;
    onewire_device_address_t address;
    uint8_t                  failures;
    bool                     fresh; /* No reading taken since the probe was found */
    int64_t                  next_scan_us;
    atomic_bool              present;
} wired_channel_t;

static wired_channel_t s_channels[] = {
    {.source = FAN_TEMP_CABINET, .gpio_num = BOARD_TEMP_CABINET_GPIO, .name = "Cabinet"},
    {.source = FAN_TEMP_INTAKE, .gpio_num = BOARD_TEMP_INTAKE_GPIO, .name = "Intake"},
};

#define WIRED_CHANNEL_COUNT (sizeof(s_channels) / sizeof(s_channels[0]))

static void wired_temp_task(void *arg);
static void wired_channel_scan(wired_channel_t *ch);
static void wired_channel_drop(wired_channel_t *ch);
static bool wired_channel_start_conversion(wired_channel_t *ch);
static void wired_channel_read(wired_channel_t *ch);
static void wired_channel_failed(wired_channel_t *ch, esp_err_t err);

esp_err_t wired_temp_init(void)
{
    /*
     * The 1-Wire and DS18B20 libraries log every failed bus reset as an error,
     * which is what an empty connector looks like on each rescan. This module
     * reports probes appearing and disappearing itself, so keep theirs quiet.
     */
    esp_log_level_set("1-wire.device", ESP_LOG_NONE);
    esp_log_level_set("ds18b20", ESP_LOG_NONE);

    for (size_t i = 0; i < WIRED_CHANNEL_COUNT; i++)
    {
        wired_channel_t *ch = &s_channels[i];

        onewire_bus_config_t bus_config = {
            .bus_gpio_num = ch->gpio_num,
            /* The PCB has a 4.7k pull-up per connector; the weak internal one
             * only helps a short probe on a bare devkit */
            .flags.en_pull_up = true,
        };
        onewire_bus_rmt_config_t rmt_config = {
            .max_rx_bytes = 10, /* 9 byte scratchpad, plus one spare */
        };

        esp_err_t err = onewire_new_bus_rmt(&bus_config, &rmt_config, &ch->bus);
        if (err != ESP_OK)
        {
            ESP_LOGE(TAG, "Failed to create 1-Wire bus on IO%d (%s)", ch->gpio_num, esp_err_to_name(err));
            return err;
        }

        atomic_init(&ch->present, false);
        ESP_LOGI(TAG, "%s probe bus on IO%d", ch->name, ch->gpio_num);
    }

    if (xTaskCreate(wired_temp_task, "wired_temp", 4096, NULL, 5, NULL) != pdPASS)
    {
        return ESP_ERR_NO_MEM;
    }

    return ESP_OK;
}

bool wired_temp_is_present(fan_temp_source_t source)
{
    for (size_t i = 0; i < WIRED_CHANNEL_COUNT; i++)
    {
        if (s_channels[i].source == source)
        {
            return atomic_load(&s_channels[i].present);
        }
    }

    return false;
}

static void wired_temp_task(void *arg)
{
    (void) arg;

    TickType_t last_wake = xTaskGetTickCount();

    while (true)
    {
        bool converting[WIRED_CHANNEL_COUNT] = {0};
        bool any_converting                  = false;

        for (size_t i = 0; i < WIRED_CHANNEL_COUNT; i++)
        {
            wired_channel_t *ch = &s_channels[i];

            if (!ch->probe && esp_timer_get_time() >= ch->next_scan_us)
            {
                wired_channel_scan(ch);
            }

            /* Start every probe converting before waiting, so both buses
             * share one conversion delay */
            if (ch->probe && wired_channel_start_conversion(ch))
            {
                converting[i]  = true;
                any_converting = true;
            }
        }

        if (any_converting)
        {
            vTaskDelay(pdMS_TO_TICKS(WIRED_TEMP_CONVERSION_MS));

            for (size_t i = 0; i < WIRED_CHANNEL_COUNT; i++)
            {
                if (converting[i])
                {
                    wired_channel_read(&s_channels[i]);
                }
            }
        }

        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(WIRED_TEMP_PERIOD_MS));
    }
}

/* Look for a DS18B20 on an empty connector */
static void wired_channel_scan(wired_channel_t *ch)
{
    onewire_device_iter_handle_t iter = NULL;
    onewire_device_t             device;

    ch->next_scan_us = esp_timer_get_time() + (int64_t) WIRED_TEMP_RESCAN_MS * 1000;

    if (onewire_new_device_iter(ch->bus, &iter) != ESP_OK)
    {
        return;
    }

    while (onewire_device_iter_get_next(iter, &device) == ESP_OK)
    {
        ds18b20_config_t config = {};

        /* Fails for anything that is not a DS18B20, so keep looking */
        if (ds18b20_new_device_from_enumeration(&device, &config, &ch->probe) == ESP_OK)
        {
            ch->address = device.address;
            break;
        }
    }

    onewire_del_device_iter(iter);

    if (!ch->probe)
    {
        return;
    }

    esp_err_t err = ds18b20_set_resolution(ch->probe, DS18B20_RESOLUTION_12B);
    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "%s probe on IO%d did not accept the resolution (%s)", ch->name, ch->gpio_num,
                 esp_err_to_name(err));
        wired_channel_drop(ch);
        return;
    }

    ch->failures = 0;
    ch->fresh    = true;
    ESP_LOGI(TAG, "%s probe %016" PRIX64 " found on IO%d", ch->name, ch->address, ch->gpio_num);
}

/* Forget a probe so the connector is scanned again */
static void wired_channel_drop(wired_channel_t *ch)
{
    if (ch->probe)
    {
        ds18b20_del_device(ch->probe);
        ch->probe = NULL;
    }

    ch->failures = 0;

    // Without the probe its last reading is stale: show "no reading" instead
    if (atomic_exchange(&ch->present, false))
    {
        fan_control_clear_temperature(ch->source);
    }
}

/*
 * Every connector carries a single probe, so SKIP ROM addresses it without the
 * 64-bit MATCH ROM, and the conversion delay is left to the caller instead of
 * ds18b20_trigger_temperature_conversion() blocking for it on each probe.
 */
static bool wired_channel_start_conversion(wired_channel_t *ch)
{
    static const uint8_t convert[] = {ONEWIRE_CMD_SKIP_ROM, 0x44 /* CONVERT T */};

    esp_err_t err = onewire_bus_reset(ch->bus);
    if (err == ESP_OK)
    {
        err = onewire_bus_write_bytes(ch->bus, convert, sizeof(convert));
    }

    if (err != ESP_OK)
    {
        wired_channel_failed(ch, err);
        return false;
    }

    return true;
}

static void wired_channel_read(wired_channel_t *ch)
{
    float     celsius = 0.0f;
    esp_err_t err     = ds18b20_get_temperature(ch->probe, &celsius);

    if (err != ESP_OK)
    {
        wired_channel_failed(ch, err);
        return;
    }

    if (celsius < WIRED_TEMP_MIN_C || celsius > WIRED_TEMP_MAX_C)
    {
        ESP_LOGW(TAG, "%s probe out of range: %.2fC", ch->name, celsius);
        wired_channel_failed(ch, ESP_ERR_INVALID_RESPONSE);
        return;
    }

    /* A probe plugged in after the conversion started still holds its power-up
     * value, which is indistinguishable from a real 85C */
    if (ch->fresh && celsius == WIRED_TEMP_POWER_ON_C)
    {
        ESP_LOGD(TAG, "%s probe still holds its power-up value", ch->name);
        return;
    }

    if (!atomic_load(&ch->present))
    {
        ESP_LOGI(TAG, "%s temperature %.1fC from the wired probe", ch->name, celsius);
    }

    ch->fresh    = false;
    ch->failures = 0;
    atomic_store(&ch->present, true);
    fan_control_report_temperature(ch->source, celsius);
}

static void wired_channel_failed(wired_channel_t *ch, esp_err_t err)
{
    ch->failures++;
    ESP_LOGD(TAG, "%s probe read failed (%s), %u in a row", ch->name, esp_err_to_name(err), (unsigned) ch->failures);

    if (ch->failures < WIRED_TEMP_MAX_FAILURES)
    {
        return;
    }

    ESP_LOGW(TAG, "%s probe on IO%d stopped answering (%s)", ch->name, ch->gpio_num, esp_err_to_name(err));
    wired_channel_drop(ch);
    ch->next_scan_us = 0; /* Look again straight away, it may only have glitched */
}
