#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C"
{
#endif

    /**
     * @brief Confirm a freshly updated image once it has proven it can run.
     *
     * With rollback enabled the bootloader starts an image written by OTA in the
     * pending verify state. Unless the firmware confirms itself the next reboot
     * reverts to the previous image, so a build that crashes during start up can
     * never leave the device looping.
     *
     * This arms a timer that confirms the running image after it has stayed up
     * for OTA_VALIDATE_DELAY_S seconds. Everything app_main() starts is running
     * by then, which is what the two faults that prompted this would have
     * tripped over. Call once, late in app_main().
     *
     * Does nothing when the running image is not on trial, which is the case
     * after a serial flash.
     *
     * @return ESP_OK on success, error code otherwise.
     */
    esp_err_t ota_rollback_init(void);

    /**
     * @brief Describe the state the running image is in, for the web interface.
     *
     * @return "trial" while on probation, "valid" once confirmed, or "unknown"
     *         when the partition has no recorded state.
     */
    const char *ota_running_state(void);

#ifdef __cplusplus
}
#endif
