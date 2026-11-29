/*
 * SPDX-FileCopyrightText: 2010-2022 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */

#include <inttypes.h>
#include <stdio.h>

#include "app_mqtt.h"
#include "config.h"
#include "console.h"
#include "esp_log.h"
#include "fan_control.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "log_buffer.h"
#include "nvs_flash.h"
#include "ota.h"
#include "provisioning.h"
#include "supply.h"
#include "system.h"
#include "webserver.h"
#include "wired_temp.h"

static const char *TAG = "main";

static void apply_config_cb(const config_data_t *cfg, void *user_ctx);

void app_main(void)
{
    log_buffer_install();

    system_init();

    // Initialize NVS flash for persistent storage
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND)
    {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }
    else
    {
        ESP_ERROR_CHECK(ret);
    }

    // Initialize configuration module
    ESP_ERROR_CHECK(config_init());

    // Register config apply callback before webserver may start
    webserver_set_config_apply_callback(apply_config_cb, NULL);

    // Fan control only writes the PWM once it has seen a proper 12V on the fan
    // rail, so the sense input has to be up first. Without it the PWM stays held.
    ret = supply_init();
    if (ret != ESP_OK)
    {
        ESP_LOGE(TAG, "+12V sense unavailable, the fan PWM will be held (%s)", esp_err_to_name(ret));
    }

    // Bring the fans up before the network so they are never left stopped
    ESP_ERROR_CHECK(fan_control_init());
    ESP_LOGI(TAG, "Fan control initialized for %u fan(s)", (unsigned) fan_control_get_fan_count());

    // The wired probes are the only temperature source; a missing one is searched for again
    ret = wired_temp_init();
    if (ret != ESP_OK)
    {
        ESP_LOGE(TAG, "Wired temperature probes unavailable (%s)", esp_err_to_name(ret));
    }

    ble_provisioning_start();

    ESP_LOGI(TAG, "Starting console...");
    ESP_ERROR_CHECK(console_start());

    // Everything is up, so a new image can start proving itself
    ESP_ERROR_CHECK(ota_rollback_init());

    while (true)
    {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

static void apply_config_cb(const config_data_t *cfg, void *user_ctx)
{
    (void) user_ctx;

    if (!cfg)
    {
        return;
    }

    fan_control_apply_config(cfg);
    mqtt_client_apply_config(cfg);
}
