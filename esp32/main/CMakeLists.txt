idf_component_register(SRCS "config.c" "log_buffer.c" "fan_control.c" "app_mqtt.c" "webserver.c" "provisioning.c" "console.c" "ota.c" "main.c" "system.c" "wired_temp.c" "supply.c"
                       REQUIRES fan console
                       PRIV_REQUIRES esp_event esp_http_server esp_netif lwip mqtt esp_wifi nvs_flash wifi_provisioning spi_flash esp_driver_ledc esp_driver_gpio esp_driver_uart esp_driver_usb_serial_jtag esp_adc app_update cjson
                       INCLUDE_DIRS ""
                       EMBED_FILES "assets/index.html"
                                   "assets/favicon.ico")
