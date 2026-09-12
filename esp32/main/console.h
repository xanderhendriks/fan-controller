#pragma once

#include "esp_err.h"

/**
 * Initialize the ESP-IDF console REPL and register the application commands.
 *
 * Commands are available over the UART and, once the network is up, over a TCP
 * connection to port 23.
 *
 * @return ESP_OK on success or an error from esp_console_* APIs.
 */
esp_err_t console_start(void);
