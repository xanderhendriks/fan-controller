#include "ota.h"

#include <stdbool.h>

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"

/*
 * How long a new image has to stay up before it is confirmed. Long enough to
 * cover start up and the first network activity, short enough that a power cut
 * shortly after an update is unlikely to cost the new image its trial.
 */
#define OTA_VALIDATE_DELAY_S 60

static const char *TAG = "ota";

static esp_timer_handle_t s_validate_timer;

static void ota_validate_cb(void *arg)
{
    (void) arg;

    esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
    if (err == ESP_OK)
    {
        ESP_LOGI(TAG, "Image confirmed after %d seconds, rollback cancelled", OTA_VALIDATE_DELAY_S);
    }
    else
    {
        ESP_LOGE(TAG, "Failed to confirm image (%s), the next reboot will roll back", esp_err_to_name(err));
    }
}

esp_err_t ota_rollback_init(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t   state;

    if (!running)
    {
        return ESP_FAIL;
    }

    if (esp_ota_get_state_partition(running, &state) != ESP_OK)
    {
        // No recorded state, which is how a serial flashed image comes up
        ESP_LOGI(TAG, "Running from %s, not an OTA image", running->label);
        return ESP_OK;
    }

    if (state != ESP_OTA_IMG_PENDING_VERIFY)
    {
        ESP_LOGI(TAG, "Running a confirmed image from %s", running->label);
        return ESP_OK;
    }

    ESP_LOGW(TAG, "Running a new image from %s on trial, confirming in %d seconds", running->label,
             OTA_VALIDATE_DELAY_S);

    const esp_timer_create_args_t timer_args = {
        .callback = ota_validate_cb,
        .name     = "ota_validate",
    };

    esp_err_t err = esp_timer_create(&timer_args, &s_validate_timer);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to create validation timer (%s)", esp_err_to_name(err));
        return err;
    }

    return esp_timer_start_once(s_validate_timer, (uint64_t) OTA_VALIDATE_DELAY_S * 1000000u);
}

const char *ota_running_state(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t   state;

    if (!running || esp_ota_get_state_partition(running, &state) != ESP_OK)
    {
        return "unknown";
    }

    return (state == ESP_OTA_IMG_PENDING_VERIFY) ? "trial" : "valid";
}
