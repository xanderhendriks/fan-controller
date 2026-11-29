#include "webserver.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "cJSON.h"
#include "config.h"
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_err.h"
#include "esp_flash.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "fan_control.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "log_buffer.h"
#include "ota.h"
#include "sdkconfig.h"
#include "lwip/inet.h"

#define STATUS_JSON_MAX_LEN 512

/* Highest rail voltage the window may name, just under the sense saturation */
#define SUPPLY_WINDOW_MAX_MV 14500

static const char *TAG = "webserver";

static config_apply_cb s_config_apply_cb  = NULL;
static void           *s_config_apply_ctx = NULL;

#define MAX_WS_CLIENTS 4
static httpd_handle_t    s_server = NULL;
static int               s_ws_fds[MAX_WS_CLIENTS];
static SemaphoreHandle_t s_ws_mutex = NULL;

void webserver_set_config_apply_callback(config_apply_cb cb, void *user_ctx)
{
    s_config_apply_cb  = cb;
    s_config_apply_ctx = user_ctx;
}

extern const uint8_t assets_index_html_start[] asm("_binary_index_html_start");
extern const uint8_t assets_index_html_end[] asm("_binary_index_html_end");
extern const uint8_t assets_favicon_ico_start[] asm("_binary_favicon_ico_start");
extern const uint8_t assets_favicon_ico_end[] asm("_binary_favicon_ico_end");

typedef struct
{
    const char    *uri;
    const uint8_t *start;
    const uint8_t *end;
} embedded_asset_t;

static const embedded_asset_t s_assets[] = {{"/index.html", assets_index_html_start, assets_index_html_end},
                                            {"/favicon.ico", assets_favicon_ico_start, assets_favicon_ico_end}};

static const char *content_type_for_path(const char *path)
{
    const char *ext = strrchr(path, '.');
    if (!ext)
    {
        return "text/plain";
    }

    if (strcasecmp(ext, ".html") == 0 || strcasecmp(ext, ".htm") == 0)
    {
        return "text/html";
    }
    if (strcasecmp(ext, ".css") == 0)
    {
        return "text/css";
    }
    if (strcasecmp(ext, ".js") == 0)
    {
        return "application/javascript";
    }
    if (strcasecmp(ext, ".json") == 0)
    {
        return "application/json";
    }
    if (strcasecmp(ext, ".png") == 0)
    {
        return "image/png";
    }
    if (strcasecmp(ext, ".jpg") == 0 || strcasecmp(ext, ".jpeg") == 0)
    {
        return "image/jpeg";
    }
    if (strcasecmp(ext, ".svg") == 0)
    {
        return "image/svg+xml";
    }
    if (strcasecmp(ext, ".ico") == 0)
    {
        return "image/x-icon";
    }

    return "application/octet-stream";
}

static const embedded_asset_t *find_asset(const char *uri_path)
{
    for (size_t i = 0; i < (sizeof(s_assets) / sizeof(s_assets[0])); ++i)
    {
        if (strcmp(uri_path, s_assets[i].uri) == 0)
        {
            return &s_assets[i];
        }
    }
    return NULL;
}

static esp_err_t send_asset(httpd_req_t *req, const embedded_asset_t *asset, const char *content_type)
{
    size_t len = asset->end - asset->start;
    httpd_resp_set_type(req, content_type);
    httpd_resp_send(req, (const char *) asset->start, len);
    return ESP_OK;
}

static esp_err_t ws_handler(httpd_req_t *req)
{
    if (req->method == HTTP_GET)
    {
        // WebSocket handshake - store client fd
        int fd = httpd_req_to_sockfd(req);
        ESP_LOGI(TAG, "WebSocket client connected, fd=%d", fd);
        xSemaphoreTake(s_ws_mutex, portMAX_DELAY);
        for (int i = 0; i < MAX_WS_CLIENTS; i++)
        {
            if (s_ws_fds[i] == -1)
            {
                s_ws_fds[i] = fd;
                break;
            }
        }
        xSemaphoreGive(s_ws_mutex);
        return ESP_OK;
    }
    // Receive and discard any incoming frame (commands come via REST).
    // Two-step receive: read the header first to get the frame length,
    // then drain the payload, so the socket buffer is always emptied.
    httpd_ws_frame_t frame;
    memset(&frame, 0, sizeof(frame));
    esp_err_t err = httpd_ws_recv_frame(req, &frame, 0);
    if (err != ESP_OK)
    {
        return err;  // Return error so httpd closes this session cleanly
    }
    if (frame.len > 0)
    {
        uint8_t *buf = malloc(frame.len);
        if (!buf)
        {
            return ESP_ERR_NO_MEM;
        }
        frame.payload = buf;
        err           = httpd_ws_recv_frame(req, &frame, frame.len);
        free(buf);
        if (err != ESP_OK)
        {
            return err;
        }
    }
    return ESP_OK;
}

static void ws_push_task(void *arg)
{
    char last[STATUS_JSON_MAX_LEN] = {0};
    char buf[STATUS_JSON_MAX_LEN];

    (void) arg;

    while (1)
    {
        vTaskDelay(pdMS_TO_TICKS(1000));

        fan_control_status_json(buf, sizeof(buf));
        if (strcmp(buf, last) == 0)
        {
            continue;
        }
        strncpy(last, buf, sizeof(last) - 1);
        last[sizeof(last) - 1] = '\0';

        httpd_ws_frame_t frame = {
            .type    = HTTPD_WS_TYPE_TEXT,
            .payload = (uint8_t *) buf,
            .len     = strlen(buf),
            .final   = true,
        };

        xSemaphoreTake(s_ws_mutex, portMAX_DELAY);
        for (int i = 0; i < MAX_WS_CLIENTS; i++)
        {
            if (s_ws_fds[i] != -1)
            {
                // A purged socket's fd can be reused by a plain HTTP connection
                if (httpd_ws_get_fd_info(s_server, s_ws_fds[i]) != HTTPD_WS_CLIENT_WEBSOCKET)
                {
                    ESP_LOGI(TAG, "WebSocket client fd=%d closed", s_ws_fds[i]);
                    s_ws_fds[i] = -1;
                    continue;
                }

                esp_err_t err = httpd_ws_send_frame_async(s_server, s_ws_fds[i], &frame);
                if (err != ESP_OK)
                {
                    ESP_LOGI(TAG, "WebSocket client fd=%d disconnected", s_ws_fds[i]);
                    s_ws_fds[i] = -1;
                }
            }
        }
        xSemaphoreGive(s_ws_mutex);
    }
}

static esp_err_t static_get_handler(httpd_req_t *req)
{
    const char *uri = req->uri;
    if (!uri || uri[0] == '\0' || strcmp(uri, "/") == 0)
    {
        return send_asset(req, &s_assets[0], "text/html");
    }

    if (strcmp(uri, "/index.html") == 0)
    {
        return send_asset(req, &s_assets[0], "text/html");
    }

    char   uri_path[256];
    size_t uri_len = strcspn(uri, "?");
    if (uri_len >= sizeof(uri_path))
    {
        httpd_resp_send_err(req, HTTPD_414_URI_TOO_LONG, "URI too long");
        return ESP_FAIL;
    }
    memcpy(uri_path, uri, uri_len);
    uri_path[uri_len] = '\0';

    const embedded_asset_t *asset = find_asset(uri_path);
    if (!asset)
    {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "File not found");
        return ESP_FAIL;
    }

    return send_asset(req, asset, content_type_for_path(uri_path));
}

static esp_err_t status_get_handler(httpd_req_t *req)
{
    char resp[STATUS_JSON_MAX_LEN];

    fan_control_status_json(resp, sizeof(resp));
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t info_get_handler(httpd_req_t *req)
{
    const esp_app_desc_t *app_desc = esp_app_get_description();
    esp_netif_t          *netif    = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");

    const char *hostname = "";
    if (netif)
    {
        esp_netif_get_hostname(netif, &hostname);
    }

    esp_netif_ip_info_t ip_info = {0};
    if (netif)
    {
        esp_netif_get_ip_info(netif, &ip_info);
    }
    char ip_str[16];
    snprintf(ip_str, sizeof(ip_str), IPSTR, IP2STR(&ip_info.ip));

    uint8_t mac[6];
    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_STA));
    char mac_str[20];
    snprintf(mac_str, sizeof(mac_str), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    esp_chip_info_t chip_info;
    esp_chip_info(&chip_info);

    char mcu_str[160];
    snprintf(mcu_str, sizeof(mcu_str), "%s (%d %s)", CONFIG_IDF_TARGET, chip_info.cores,
             chip_info.cores == 1 ? "core" : "cores");

    uint32_t flash_size = 0;
    esp_flash_get_size(NULL, &flash_size);
    char flash_str[32];
    snprintf(flash_str, sizeof(flash_str), "%" PRIu32 "MB %s flash", flash_size / (uint32_t) (1024 * 1024),
             (chip_info.features & CHIP_FEATURE_EMB_FLASH) ? "embedded" : "external");

    uint32_t min_heap = esp_get_minimum_free_heap_size();
    char     heap_str[32];
    snprintf(heap_str, sizeof(heap_str), "%" PRIu32 " bytes", min_heap);

    char resp[576];
    snprintf(resp, sizeof(resp),
             "{\"hostname\":\"%s\",\"ip_address\":\"%s\",\"mac_address\":\"%s\","
             "\"app_version\":\"%s\",\"compile_time\":\"%s %s\",\"idf_version\":\"%s\","
             "\"mcu\":\"%s\",\"flash\":\"%s\",\"min_heap\":\"%s\",\"fan_count\":%u,\"ota_state\":\"%s\"}",
             hostname ? hostname : "", ip_str, mac_str, app_desc ? app_desc->version : "",
             app_desc ? app_desc->date : "", app_desc ? app_desc->time : "", app_desc ? app_desc->idf_ver : "", mcu_str,
             flash_str, heap_str, (unsigned) fan_control_get_fan_count(), ota_running_state());

    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t ota_post_handler(httpd_req_t *req)
{
    if (req->content_len <= 0)
    {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "No data");
        return ESP_FAIL;
    }

    const esp_partition_t *update_partition = esp_ota_get_next_update_partition(NULL);
    if (!update_partition)
    {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No OTA partition");
        return ESP_FAIL;
    }

    esp_ota_handle_t ota_handle = 0;
    esp_err_t        err        = esp_ota_begin(update_partition, OTA_SIZE_UNKNOWN, &ota_handle);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "esp_ota_begin failed (%s)", esp_err_to_name(err));
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OTA begin failed");
        return ESP_FAIL;
    }

    /* On the heap: esp_ota_end() verifies the whole image and needs most of the
     * HTTP server task's stack for itself. */
    const int buf_len = 1024;
    char     *buf     = malloc(buf_len);
    if (!buf)
    {
        esp_ota_abort(ota_handle);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
        return ESP_FAIL;
    }

    int remaining = req->content_len;
    while (remaining > 0)
    {
        int received = httpd_req_recv(req, buf, remaining > buf_len ? buf_len : remaining);
        if (received == HTTPD_SOCK_ERR_TIMEOUT)
        {
            // Slow Wi-Fi: keep waiting rather than abandon a half written image
            continue;
        }
        if (received <= 0)
        {
            free(buf);
            esp_ota_abort(ota_handle);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OTA receive failed");
            return ESP_FAIL;
        }
        err = esp_ota_write(ota_handle, buf, received);
        if (err != ESP_OK)
        {
            free(buf);
            esp_ota_abort(ota_handle);
            ESP_LOGE(TAG, "esp_ota_write failed (%s)", esp_err_to_name(err));
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OTA write failed");
            return ESP_FAIL;
        }
        remaining -= received;
    }
    free(buf);

    err = esp_ota_end(ota_handle);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "esp_ota_end failed (%s)", esp_err_to_name(err));
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OTA end failed");
        return ESP_FAIL;
    }

    err = esp_ota_set_boot_partition(update_partition);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "esp_ota_set_boot_partition failed (%s)", esp_err_to_name(err));
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OTA set boot failed");
        return ESP_FAIL;
    }

    httpd_resp_sendstr(req, "OK");
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
    return ESP_OK;
}

static esp_err_t reboot_post_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, "{\"status\":\"rebooting\"}");
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
    return ESP_OK;
}

static esp_err_t config_get_handler(httpd_req_t *req)
{
    config_data_t config;
    esp_err_t     err = config_get(&config);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to get config (%s)", esp_err_to_name(err));
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to get config");
        return ESP_FAIL;
    }

    char resp[768];
    snprintf(resp, sizeof(resp),
             "{\"mqtt_server\":\"%s\",\"mqtt_port\":%u,\"mqtt_topic\":\"%s\","
             "\"mqtt_cabinet_topic\":\"%s\",\"mqtt_intake_topic\":\"%s\","
             "\"fan_mode\":\"%s\",\"manual_duty\":%u,\"min_duty\":%u,\"failsafe_duty\":%u,"
             "\"temp_min_c\":%.1f,\"temp_max_c\":%.1f,\"min_delta_c\":%.1f,"
             "\"temp_timeout_s\":%u,\"publish_s\":%u,\"supply_min_mv\":%u,\"supply_max_mv\":%u}",
             config.mqtt_server, (unsigned) config.mqtt_port, config.mqtt_topic, config.mqtt_cabinet_topic,
             config.mqtt_intake_topic, config.fan_mode == FAN_MODE_MANUAL ? "manual" : "auto",
             (unsigned) config.manual_duty, (unsigned) config.min_duty, (unsigned) config.failsafe_duty,
             config.temp_min_c, config.temp_max_c, config.min_delta_c, (unsigned) config.temp_timeout_s,
             (unsigned) config.publish_s, (unsigned) config.supply_min_mv, (unsigned) config.supply_max_mv);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static void config_set_string(cJSON *json, const char *name, char *dest, size_t max_len)
{
    cJSON *item = cJSON_GetObjectItem(json, name);
    if (item && cJSON_IsString(item))
    {
        strncpy(dest, item->valuestring, max_len - 1);
        dest[max_len - 1] = '\0';
    }
}

static void config_set_duty(cJSON *json, const char *name, uint8_t *dest)
{
    cJSON *item = cJSON_GetObjectItem(json, name);
    if (item && cJSON_IsNumber(item) && item->valueint >= 0 && item->valueint <= 100)
    {
        *dest = (uint8_t) item->valueint;
    }
}

static void config_set_u16(cJSON *json, const char *name, uint16_t *dest, int min, int max)
{
    cJSON *item = cJSON_GetObjectItem(json, name);
    if (item && cJSON_IsNumber(item) && item->valueint >= min && item->valueint <= max)
    {
        *dest = (uint16_t) item->valueint;
    }
}

static void config_set_temperature(cJSON *json, const char *name, float *dest)
{
    cJSON *item = cJSON_GetObjectItem(json, name);
    if (item && cJSON_IsNumber(item) && item->valuedouble >= -55.0 && item->valuedouble <= 125.0)
    {
        *dest = (float) item->valuedouble;
    }
}

static esp_err_t config_set_handler(httpd_req_t *req)
{
    if (req->content_len <= 0 || req->content_len > 1024)
    {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid content length");
        return ESP_FAIL;
    }

    char *buf = malloc(req->content_len + 1);
    if (!buf)
    {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
        return ESP_FAIL;
    }

    int received = httpd_req_recv(req, buf, req->content_len);
    if (received <= 0)
    {
        free(buf);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Failed to receive data");
        return ESP_FAIL;
    }
    buf[received] = '\0';

    cJSON *json = cJSON_Parse(buf);
    free(buf);

    if (!json)
    {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }

    config_data_t config;
    config_get(&config);  // Load current config as base

    config_set_string(json, "mqtt_server", config.mqtt_server, CONFIG_MQTT_SERVER_MAX_LEN);
    config_set_string(json, "mqtt_topic", config.mqtt_topic, CONFIG_MQTT_TOPIC_MAX_LEN);
    config_set_string(json, "mqtt_cabinet_topic", config.mqtt_cabinet_topic, CONFIG_MQTT_TOPIC_MAX_LEN);
    config_set_string(json, "mqtt_intake_topic", config.mqtt_intake_topic, CONFIG_MQTT_TOPIC_MAX_LEN);
    config_set_u16(json, "mqtt_port", &config.mqtt_port, 1, 65535);
    config_set_u16(json, "temp_timeout_s", &config.temp_timeout_s, 0, 3600);
    config_set_u16(json, "publish_s", &config.publish_s, 1, 3600);
    config_set_duty(json, "manual_duty", &config.manual_duty);
    config_set_duty(json, "min_duty", &config.min_duty);
    config_set_duty(json, "failsafe_duty", &config.failsafe_duty);
    config_set_temperature(json, "temp_min_c", &config.temp_min_c);
    config_set_temperature(json, "temp_max_c", &config.temp_max_c);
    config_set_temperature(json, "min_delta_c", &config.min_delta_c);
    // Bounded by what the sense divider can read: it saturates around 14.6V
    config_set_u16(json, "supply_min_mv", &config.supply_min_mv, 1000, SUPPLY_WINDOW_MAX_MV);
    config_set_u16(json, "supply_max_mv", &config.supply_max_mv, 1000, SUPPLY_WINDOW_MAX_MV);

    cJSON *fan_mode = cJSON_GetObjectItem(json, "fan_mode");
    if (fan_mode && cJSON_IsString(fan_mode))
    {
        config.fan_mode = (strcasecmp(fan_mode->valuestring, "manual") == 0) ? FAN_MODE_MANUAL : FAN_MODE_AUTO;
    }

    cJSON_Delete(json);

    // An empty window would hold the fan PWM forever
    if (config.supply_min_mv >= config.supply_max_mv)
    {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Supply minimum must be below the maximum");
        return ESP_FAIL;
    }

    esp_err_t err = config_save(&config);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to save config (%s)", esp_err_to_name(err));
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to save config");
        return ESP_FAIL;
    }

    if (s_config_apply_cb)
    {
        s_config_apply_cb(&config, s_config_apply_ctx);
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, "{\"status\":\"ok\"}");
    return ESP_OK;
}

/*
 * POST /fan/set with {"pwm":60} to drive the fans, or {"mode":"auto"} to hand
 * control back to the temperature curve. Both fans share one PWM output, so the
 * duty cycle always applies to all of them.
 */
static esp_err_t fan_set_handler(httpd_req_t *req)
{
    if (req->content_len <= 0 || req->content_len > 256)
    {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid content length");
        return ESP_FAIL;
    }

    char *buf = malloc(req->content_len + 1);
    if (!buf)
    {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
        return ESP_FAIL;
    }

    int received = httpd_req_recv(req, buf, req->content_len);
    if (received <= 0)
    {
        free(buf);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Failed to receive data");
        return ESP_FAIL;
    }
    buf[received] = '\0';

    cJSON *json = cJSON_Parse(buf);
    free(buf);

    if (!json)
    {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }

    cJSON *mode = cJSON_GetObjectItem(json, "mode");
    if (mode && cJSON_IsString(mode))
    {
        fan_mode_t requested = (strcasecmp(mode->valuestring, "manual") == 0) ? FAN_MODE_MANUAL : FAN_MODE_AUTO;
        cJSON_Delete(json);

        if (fan_control_set_mode(requested) != ESP_OK)
        {
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to set mode");
            return ESP_FAIL;
        }

        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, "{\"status\":\"ok\"}");
        return ESP_OK;
    }

    cJSON *pwm = cJSON_GetObjectItem(json, "pwm");
    if (!pwm || !cJSON_IsNumber(pwm))
    {
        cJSON_Delete(json);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing pwm field");
        return ESP_FAIL;
    }

    int duty = pwm->valueint;
    cJSON_Delete(json);

    if (duty < 0 || duty > 100)
    {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Duty cycle out of range");
        return ESP_FAIL;
    }

    if (fan_control_set_duty((uint8_t) duty) != ESP_OK)
    {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to set fan speed");
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, "{\"status\":\"ok\"}");
    return ESP_OK;
}

static esp_err_t logs_get_handler(httpd_req_t *req)
{
    char *buf = malloc(LOG_BUF_SIZE + 1);
    if (!buf)
    {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
        return ESP_FAIL;
    }
    log_buffer_get(buf, LOG_BUF_SIZE + 1);
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_send(req, buf, HTTPD_RESP_USE_STRLEN);
    free(buf);
    return ESP_OK;
}

void webserver_start(void)
{
    // Initialise WebSocket state
    s_ws_mutex = xSemaphoreCreateMutex();
    for (int i = 0; i < MAX_WS_CLIENTS; i++)
    {
        s_ws_fds[i] = -1;
    }

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();

    config.uri_match_fn     = httpd_uri_match_wildcard;
    config.max_uri_handlers = 14;
    /* Handlers keep a config_data_t on the stack and call into fan control and
     * NVS, which leaves the 4 kB default with too little margin. */
    config.stack_size = 8192;
    /* Every open browser tab holds a WebSocket plus keep-alive connections. Once
     * the pool is exhausted new connections are dropped, which locks everyone out
     * of the UI, so recycle the least recently used socket instead. */
    config.max_open_sockets = CONFIG_LWIP_MAX_SOCKETS - 6;
    config.lru_purge_enable = true;

    ESP_LOGI(TAG, "Starting HTTP server on port %d", config.server_port);
    if (httpd_start(&s_server, &config) != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to start HTTP server");
        return;
    }

    httpd_uri_t status_uri = {
        .uri      = "/status/get",
        .method   = HTTP_GET,
        .handler  = status_get_handler,
        .user_ctx = NULL,
    };
    httpd_uri_t info_uri = {
        .uri      = "/info/get",
        .method   = HTTP_GET,
        .handler  = info_get_handler,
        .user_ctx = NULL,
    };
    httpd_uri_t ota_uri = {
        .uri      = "/update",
        .method   = HTTP_POST,
        .handler  = ota_post_handler,
        .user_ctx = NULL,
    };
    httpd_uri_t reboot_uri = {
        .uri      = "/reboot",
        .method   = HTTP_POST,
        .handler  = reboot_post_handler,
        .user_ctx = NULL,
    };
    httpd_uri_t config_get_uri = {
        .uri      = "/config/get",
        .method   = HTTP_GET,
        .handler  = config_get_handler,
        .user_ctx = NULL,
    };
    httpd_uri_t config_set_uri = {
        .uri      = "/config/set",
        .method   = HTTP_POST,
        .handler  = config_set_handler,
        .user_ctx = NULL,
    };
    httpd_uri_t fan_set_uri = {
        .uri      = "/fan/set",
        .method   = HTTP_POST,
        .handler  = fan_set_handler,
        .user_ctx = NULL,
    };
    httpd_uri_t logs_uri = {
        .uri      = "/logs/get",
        .method   = HTTP_GET,
        .handler  = logs_get_handler,
        .user_ctx = NULL,
    };
    httpd_uri_t ws_uri = {
        .uri          = "/ws",
        .method       = HTTP_GET,
        .handler      = ws_handler,
        .user_ctx     = NULL,
        .is_websocket = true,
    };
    httpd_uri_t static_uri = {
        .uri      = "/*",
        .method   = HTTP_GET,
        .handler  = static_get_handler,
        .user_ctx = NULL,
    };

    httpd_register_uri_handler(s_server, &logs_uri);
    httpd_register_uri_handler(s_server, &ws_uri);
    httpd_register_uri_handler(s_server, &status_uri);
    httpd_register_uri_handler(s_server, &info_uri);
    httpd_register_uri_handler(s_server, &ota_uri);
    httpd_register_uri_handler(s_server, &reboot_uri);
    httpd_register_uri_handler(s_server, &config_get_uri);
    httpd_register_uri_handler(s_server, &config_set_uri);
    httpd_register_uri_handler(s_server, &fan_set_uri);
    httpd_register_uri_handler(s_server, &static_uri);

    xTaskCreate(ws_push_task, "ws_push", 4096, NULL, 5, NULL);
}
