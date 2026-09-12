#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "config.h"

/**
 * @brief Start the MQTT client using the stored configuration.
 *
 * Called once the network is up. Does nothing when the client is already running.
 */
void mqtt_client_start(void);

/**
 * @brief Restart the MQTT client against a new configuration.
 */
void mqtt_client_apply_config(const config_data_t *cfg);

/**
 * @brief Publish the current controller status.
 *
 * The payload is the JSON object produced by fan_control_status_json(), so it
 * carries the control mode, the temperature in use and the PWM duty cycle plus
 * tachometer reading of every fan.
 */
void mqtt_publish_status(void);
