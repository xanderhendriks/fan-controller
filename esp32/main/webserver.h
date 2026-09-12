#pragma once

#include "config.h"

typedef void (*config_apply_cb)(const config_data_t *cfg, void *user_ctx);

/**
 * Register the callback invoked after the configuration page stores new settings.
 * Must be called before the web server starts.
 */
void webserver_set_config_apply_callback(config_apply_cb cb, void *user_ctx);

/**
 * Start the HTTP server serving the embedded web interface, the REST API and
 * the OTA firmware update endpoint.
 */
void webserver_start(void);
