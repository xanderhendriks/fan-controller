#pragma once

/**
 * Bring up Wi-Fi, running BLE provisioning first when no credentials are stored.
 * The web server and the MQTT client are started once an IP address is obtained.
 */
void ble_provisioning_start(void);
