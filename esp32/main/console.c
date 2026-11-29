#include "console.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "argtable3/argtable3.h"
#include "config.h"
#include "esp_console.h"
#include "esp_log.h"
#include "esp_vfs.h"
#include "fan_control.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "lwip/sys.h"
#include "sdkconfig.h"
#include "supply.h"

/*
 * The interactive console follows the primary console selected in sdkconfig:
 * the chip's built-in USB-Serial-JTAG port (/dev/ttyACM0 on the host, the same
 * port used for flashing) or UART0.
 */
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#include "driver/usb_serial_jtag.h"
#define CONSOLE_TRANSPORT "USB-Serial-JTAG"
#else
#include "driver/uart.h"
#define CONSOLE_TRANSPORT "UART"
#endif

#define CONSOLE_PROMPT "fan_controller> "

static const char         *TAG = "console";
static esp_console_repl_t *s_repl;

typedef struct fan_pwm_args
{
    struct arg_int *percent;
    struct arg_end *end;
} fan_pwm_args_t;

typedef struct fan_speed_args
{
    struct arg_int *fan;
    struct arg_end *end;
} fan_speed_args_t;

typedef struct fan_mode_args
{
    struct arg_str *mode;
    struct arg_end *end;
} fan_mode_args_t;

typedef struct temperature_args
{
    struct arg_dbl *cabinet;
    struct arg_dbl *intake;
    struct arg_end *end;
} temperature_args_t;

static fan_pwm_args_t     s_fan_pwm_args;
static fan_speed_args_t   s_fan_speed_args;
static fan_mode_args_t    s_fan_mode_args;
static temperature_args_t s_temperature_args;

static esp_err_t register_fan_pwm_command(void);
static esp_err_t register_fan_speed_command(void);
static esp_err_t register_fan_status_command(void);
static esp_err_t register_fan_mode_command(void);
static esp_err_t register_temperature_command(void);
static esp_err_t register_config_show_command(void);

static int cmd_fan_pwm(int argc, char **argv);
static int cmd_fan_speed(int argc, char **argv);
static int cmd_fan_status(int argc, char **argv);
static int cmd_fan_mode(int argc, char **argv);
static int cmd_temperature(int argc, char **argv);
static int cmd_config_show(int argc, char **argv);
static esp_err_t register_supply_command(void);
static int       cmd_supply(int argc, char **argv);

static void    tcp_console_start(void);
static void    tcp_console_task(void *arg);
static void    tcp_console_install_stdout(void);
static int     tcp_console_open(const char *path, int flags, int mode);
static int     tcp_console_close(int fd);
static ssize_t tcp_console_write(int fd, const void *data, size_t size);
static int     tcp_console_fstat(int fd, struct stat *st);

static int               s_tcp_client_fd = -1;
static SemaphoreHandle_t s_tcp_client_lock;

esp_err_t console_start(void)
{
    esp_err_t err;

    esp_console_repl_config_t repl_config = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    repl_config.prompt                    = CONSOLE_PROMPT;
    repl_config.max_cmdline_length        = 64;

#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    esp_console_dev_usb_serial_jtag_config_t repl_usb = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();

    err = esp_console_new_repl_usb_serial_jtag(&repl_usb, &repl_config, &s_repl);
#else
    esp_console_dev_uart_config_t repl_uart = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();

    err = esp_console_new_repl_uart(&repl_uart, &repl_config, &s_repl);
#endif
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to create " CONSOLE_TRANSPORT " REPL (%s)", esp_err_to_name(err));
        return err;
    }

    esp_console_register_help_command();

    err = register_fan_pwm_command();
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to register fan_pwm command (%s)", esp_err_to_name(err));
        return err;
    }

    err = register_fan_speed_command();
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to register fan_speed command (%s)", esp_err_to_name(err));
        return err;
    }

    err = register_fan_status_command();
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to register fan_status command (%s)", esp_err_to_name(err));
        return err;
    }

    err = register_fan_mode_command();
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to register fan_mode command (%s)", esp_err_to_name(err));
        return err;
    }

    err = register_temperature_command();
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to register temperature command (%s)", esp_err_to_name(err));
        return err;
    }

    err = register_config_show_command();
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to register config_show command (%s)", esp_err_to_name(err));
        return err;
    }

    err = register_supply_command();
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to register supply command (%s)", esp_err_to_name(err));
        return err;
    }

    err = esp_console_start_repl(s_repl);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to start console REPL (%s)", esp_err_to_name(err));
        return err;
    }

    tcp_console_install_stdout();
    tcp_console_start();

    ESP_LOGI(TAG, "Console ready. Type 'help' to list commands.");
    return ESP_OK;
}

static esp_err_t register_fan_pwm_command(void)
{
    s_fan_pwm_args.percent = arg_int1(NULL, NULL, "<percent>", "Duty cycle 0-100");
    s_fan_pwm_args.end     = arg_end(2);

    const esp_console_cmd_t cmd = {
        .command  = "fan_pwm",
        .help     = "Set the shared fan PWM duty cycle, switches to manual control",
        .hint     = NULL,
        .func     = &cmd_fan_pwm,
        .argtable = &s_fan_pwm_args,
    };

    return esp_console_cmd_register(&cmd);
}

static esp_err_t register_fan_speed_command(void)
{
    s_fan_speed_args.fan = arg_int0("f", "fan", "<n>", "Fan number, 1 based, defaults to 1");
    s_fan_speed_args.end = arg_end(2);

    const esp_console_cmd_t cmd = {
        .command  = "fan_speed",
        .help     = "Read the fan speed in RPM from the tachometer",
        .hint     = NULL,
        .func     = &cmd_fan_speed,
        .argtable = &s_fan_speed_args,
    };

    return esp_console_cmd_register(&cmd);
}

static esp_err_t register_fan_status_command(void)
{
    const esp_console_cmd_t cmd = {
        .command  = "fan_status",
        .help     = "Show mode, temperature, PWM and RPM for every fan",
        .hint     = NULL,
        .func     = &cmd_fan_status,
        .argtable = NULL,
    };

    return esp_console_cmd_register(&cmd);
}

static esp_err_t register_fan_mode_command(void)
{
    s_fan_mode_args.mode = arg_str1(NULL, NULL, "<auto|manual>", "Temperature driven or manual control");
    s_fan_mode_args.end  = arg_end(2);

    const esp_console_cmd_t cmd = {
        .command  = "fan_mode",
        .help     = "Select automatic or manual fan control",
        .hint     = NULL,
        .func     = &cmd_fan_mode,
        .argtable = &s_fan_mode_args,
    };

    return esp_console_cmd_register(&cmd);
}

static esp_err_t register_temperature_command(void)
{
    s_temperature_args.cabinet = arg_dbl0("c", "cabinet", "<celsius>", "Inject a cabinet reading for testing");
    s_temperature_args.intake  = arg_dbl0("i", "intake", "<celsius>", "Inject an intake reading for testing");
    s_temperature_args.end     = arg_end(3);

    const esp_console_cmd_t cmd = {
        .command  = "temperature",
        .help     = "Show both sensor temperatures, or inject one for testing",
        .hint     = NULL,
        .func     = &cmd_temperature,
        .argtable = &s_temperature_args,
    };

    return esp_console_cmd_register(&cmd);
}

static esp_err_t register_config_show_command(void)
{
    const esp_console_cmd_t cmd = {
        .command  = "config_show",
        .help     = "Print the stored configuration",
        .hint     = NULL,
        .func     = &cmd_config_show,
        .argtable = NULL,
    };

    return esp_console_cmd_register(&cmd);
}

/* Resolve the optional fan argument to a zero based index */
static bool console_fan_index(struct arg_int *arg, uint8_t *index)
{
    int requested = (arg->count > 0) ? arg->ival[0] : 1;

    if (requested < 1 || requested > fan_control_get_fan_count())
    {
        printf("Fan must be between 1 and %u\n", (unsigned) fan_control_get_fan_count());
        return false;
    }

    *index = (uint8_t) (requested - 1);
    return true;
}

static int cmd_fan_pwm(int argc, char **argv)
{
    int nerrors = arg_parse(argc, argv, (void **) &s_fan_pwm_args);
    if (nerrors != 0)
    {
        arg_print_errors(stderr, s_fan_pwm_args.end, argv[0]);
        return 1;
    }

    int percent = s_fan_pwm_args.percent->ival[0];
    if (percent < 0 || percent > 100)
    {
        printf("Duty cycle must be 0-100\n");
        return 1;
    }

    esp_err_t err = fan_control_set_duty((uint8_t) percent);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to set fan speed (%s)", esp_err_to_name(err));
        return 1;
    }

    printf("All fans set to %d%% (manual mode)\n", percent);
    return 0;
}

static int cmd_fan_speed(int argc, char **argv)
{
    uint8_t  index;
    uint32_t rpm = 0;

    int nerrors = arg_parse(argc, argv, (void **) &s_fan_speed_args);
    if (nerrors != 0)
    {
        arg_print_errors(stderr, s_fan_speed_args.end, argv[0]);
        return 1;
    }

    if (!console_fan_index(s_fan_speed_args.fan, &index))
    {
        return 1;
    }

    esp_err_t err = fan_control_get_rpm(index, &rpm);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to read fan speed (%s)", esp_err_to_name(err));
        return 1;
    }

    printf("Fan %u: %" PRIu32 " RPM\n", (unsigned) (index + 1), rpm);
    return 0;
}

static int cmd_fan_status(int argc, char **argv)
{
    float   temperature = 0.0f;
    uint8_t duty        = 0;

    (void) argc;
    (void) argv;

    printf("Mode: %s\n", fan_control_get_mode() == FAN_MODE_MANUAL ? "manual" : "auto");

    if (fan_control_get_temperature(FAN_TEMP_CABINET, &temperature))
    {
        printf("Cabinet: %.1f C\n", temperature);
    }
    else
    {
        printf("Cabinet: no reading (running at the failsafe duty cycle)\n");
    }

    if (fan_control_get_temperature(FAN_TEMP_INTAKE, &temperature))
    {
        printf("Intake:  %.1f C\n", temperature);
    }
    else
    {
        printf("Intake:  no reading\n");
    }

    fan_control_get_duty(&duty);
    printf("PWM: %u%% (shared by all fans)\n", (unsigned) duty);

    for (uint8_t i = 0; i < fan_control_get_fan_count(); i++)
    {
        uint32_t rpm = 0;
        if (fan_control_get_rpm(i, &rpm) != ESP_OK)
        {
            continue;
        }

        printf("Fan %u: %" PRIu32 " RPM\n", (unsigned) (i + 1), rpm);
    }

    return 0;
}

static int cmd_fan_mode(int argc, char **argv)
{
    fan_mode_t mode;

    int nerrors = arg_parse(argc, argv, (void **) &s_fan_mode_args);
    if (nerrors != 0)
    {
        arg_print_errors(stderr, s_fan_mode_args.end, argv[0]);
        return 1;
    }

    const char *requested = s_fan_mode_args.mode->sval[0];
    if (strcmp(requested, "auto") == 0)
    {
        mode = FAN_MODE_AUTO;
    }
    else if (strcmp(requested, "manual") == 0)
    {
        mode = FAN_MODE_MANUAL;
    }
    else
    {
        printf("Mode must be auto or manual\n");
        return 1;
    }

    esp_err_t err = fan_control_set_mode(mode);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to set mode (%s)", esp_err_to_name(err));
        return 1;
    }

    printf("Control mode set to %s\n", requested);
    return 0;
}

static void print_temperature(const char *label, fan_temp_source_t source)
{
    float celsius = 0.0f;

    if (fan_control_get_temperature(source, &celsius))
    {
        printf("%-9s %.1f C\n", label, celsius);
    }
    else
    {
        printf("%-9s no reading\n", label);
    }
}

static int cmd_temperature(int argc, char **argv)
{
    bool injected = false;

    int nerrors = arg_parse(argc, argv, (void **) &s_temperature_args);
    if (nerrors != 0)
    {
        arg_print_errors(stderr, s_temperature_args.end, argv[0]);
        return 1;
    }

    if (s_temperature_args.cabinet->count > 0)
    {
        float celsius = (float) s_temperature_args.cabinet->dval[0];
        fan_control_report_temperature(FAN_TEMP_CABINET, celsius);
        printf("Injected cabinet %.1f C\n", celsius);
        injected = true;
    }

    if (s_temperature_args.intake->count > 0)
    {
        float celsius = (float) s_temperature_args.intake->dval[0];
        fan_control_report_temperature(FAN_TEMP_INTAKE, celsius);
        printf("Injected intake %.1f C\n", celsius);
        injected = true;
    }

    if (injected)
    {
        return 0;
    }

    print_temperature("Cabinet:", FAN_TEMP_CABINET);
    print_temperature("Intake:", FAN_TEMP_INTAKE);
    return 0;
}

static esp_err_t register_supply_command(void)
{
    const esp_console_cmd_t cmd = {
        .command  = "supply",
        .help     = "Measure the +12V fan supply on the +12V_SENSE input",
        .hint     = NULL,
        .func     = &cmd_supply,
        .argtable = NULL,
    };

    return esp_console_cmd_register(&cmd);
}

static int cmd_supply(int argc, char **argv)
{
    supply_reading_t reading;

    (void) argc;
    (void) argv;

    esp_err_t err = supply_read(&reading);
    if (err != ESP_OK)
    {
        printf("Failed to read the supply (%s)\n", esp_err_to_name(err));
        return 1;
    }

    printf("+12V rail: %s%" PRIu32 ".%02" PRIu32 " V\n", reading.saturated ? ">= " : "",
           reading.supply_mv / 1000, (reading.supply_mv % 1000) / 10);
    printf("Pin:       %" PRIu32 " mV (raw %d%s)\n", reading.pin_mv, reading.raw,
           reading.calibrated ? "" : ", uncalibrated");

    if (reading.saturated)
    {
        printf("The ADC is at full scale, the rail is at or above this value\n");
    }

    return 0;
}

static int cmd_config_show(int argc, char **argv)
{
    config_data_t cfg;

    (void) argc;
    (void) argv;

    if (config_get(&cfg) != ESP_OK)
    {
        printf("Failed to read configuration\n");
        return 1;
    }

    printf("MQTT server:       %s:%u\n", cfg.mqtt_server, (unsigned) cfg.mqtt_port);
    printf("MQTT base topic:   %s\n", cfg.mqtt_topic);
    printf("Cabinet publish:   %s\n", cfg.mqtt_cabinet_topic);
    printf("Intake publish:    %s\n", cfg.mqtt_intake_topic);
    printf("Mode:              %s\n", cfg.fan_mode == FAN_MODE_MANUAL ? "manual" : "auto");
    printf("Manual duty:       %u%%\n", (unsigned) cfg.manual_duty);
    printf("Minimum duty:      %u%%\n", (unsigned) cfg.min_duty);
    printf("Failsafe duty:     %u%%\n", (unsigned) cfg.failsafe_duty);
    printf("Curve:             %.1f C to %.1f C\n", cfg.temp_min_c, cfg.temp_max_c);
    printf("Minimum delta:     %.1f C\n", cfg.min_delta_c);
    printf("Sensor timeout:    %u s\n", (unsigned) cfg.temp_timeout_s);
    printf("Publish interval:  %u s\n", (unsigned) cfg.publish_s);

    return 0;
}

static void tcp_console_start(void)
{
    const uint32_t stack_size = 4096;
    s_tcp_client_lock         = xSemaphoreCreateMutex();
    if (xTaskCreate(tcp_console_task, "tcp_console", stack_size, NULL, 4, NULL) != pdPASS)
    {
        ESP_LOGW(TAG, "Failed to start TCP console task");
    }
}

static void tcp_console_install_stdout(void)
{
    static const esp_vfs_t vfs = {
        .flags = ESP_VFS_FLAG_DEFAULT,
        .write = tcp_console_write,
        .open  = tcp_console_open,
        .close = tcp_console_close,
        .fstat = tcp_console_fstat,
    };

    if (esp_vfs_register("/dev/tcpcon", &vfs, NULL) != ESP_OK)
    {
        ESP_LOGW(TAG, "Failed to register TCP console VFS");
        return;
    }

    freopen("/dev/tcpcon", "w", stdout);
    freopen("/dev/tcpcon", "w", stderr);
    setvbuf(stdout, NULL, _IOLBF, 0);
}

static int tcp_console_open(const char *path, int flags, int mode)
{
    (void) path;
    (void) flags;
    (void) mode;
    return 0;
}

static int tcp_console_close(int fd)
{
    (void) fd;
    return 0;
}

static ssize_t tcp_console_write(int fd, const void *data, size_t size)
{
    (void) fd;

    if (data && size > 0)
    {
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
        /* With no host reading the port the TX buffer never drains, so only
         * wait for space while a host is attached; otherwise drop the output
         * instead of stalling every log call. */
        TickType_t wait = usb_serial_jtag_is_connected() ? pdMS_TO_TICKS(20) : 0;
        usb_serial_jtag_write_bytes(data, size, wait);
#else
        uart_write_bytes(CONFIG_ESP_CONSOLE_UART_NUM, data, size);
#endif
    }

    if (data && size > 0 && s_tcp_client_lock && xSemaphoreTake(s_tcp_client_lock, 0) == pdTRUE)
    {
        int sock = s_tcp_client_fd;
        xSemaphoreGive(s_tcp_client_lock);
        if (sock >= 0)
        {
            send(sock, data, size, 0);
        }
    }

    return size;
}

static int tcp_console_fstat(int fd, struct stat *st)
{
    (void) fd;
    if (!st)
    {
        return -1;
    }
    st->st_mode = S_IFCHR;
    return 0;
}

static void tcp_console_task(void *arg)
{
    (void) arg;

    const int port        = 23;
    int       listen_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (listen_sock < 0)
    {
        ESP_LOGE(TAG, "TCP socket create failed");
        vTaskDelete(NULL);
        return;
    }

    int opt = 1;
    setsockopt(listen_sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr = {
        .sin_family      = AF_INET,
        .sin_port        = htons(port),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };

    if (bind(listen_sock, (struct sockaddr *) &addr, sizeof(addr)) < 0)
    {
        ESP_LOGE(TAG, "TCP bind failed");
        close(listen_sock);
        vTaskDelete(NULL);
        return;
    }

    if (listen(listen_sock, 1) < 0)
    {
        ESP_LOGE(TAG, "TCP listen failed");
        close(listen_sock);
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "TCP console listening on port %d", port);

    while (true)
    {
        struct sockaddr_in6 source_addr;
        socklen_t           addr_len = sizeof(source_addr);
        int                 sock     = accept(listen_sock, (struct sockaddr *) &source_addr, &addr_len);
        if (sock < 0)
        {
            ESP_LOGW(TAG, "TCP accept failed");
            continue;
        }

        if (s_tcp_client_lock && xSemaphoreTake(s_tcp_client_lock, portMAX_DELAY) == pdTRUE)
        {
            s_tcp_client_fd = sock;
            xSemaphoreGive(s_tcp_client_lock);
        }

        const char *banner = "Connected to fan_controller console\r\nType 'help' for commands.\r\n";
        send(sock, banner, strlen(banner), 0);

        char line[128];
        int  len = 0;
        send(sock, CONSOLE_PROMPT, strlen(CONSOLE_PROMPT), 0);

        while (true)
        {
            unsigned char ch = 0;
            int           r  = recv(sock, &ch, 1, 0);
            if (r <= 0)
            {
                break;
            }

            if (ch == 0xFF)
            {
                unsigned char ignore[2];
                recv(sock, ignore, sizeof(ignore), 0);
                continue;
            }

            if (ch == '\r' || ch == '\n')
            {
                line[len] = '\0';
                if (len > 0)
                {
                    int       cmd_ret = 0;
                    esp_err_t err     = esp_console_run(line, &cmd_ret);
                    if (err == ESP_OK && cmd_ret == ESP_OK)
                    {
                        send(sock, "OK\r\n", 4, 0);
                    }
                    else
                    {
                        send(sock, "ERR\r\n", 5, 0);
                    }
                    len = 0;
                }
                send(sock, CONSOLE_PROMPT, strlen(CONSOLE_PROMPT), 0);
                continue;
            }

            if (ch == '\b' || ch == 0x7F)
            {
                if (len > 0)
                {
                    len--;
                }
                continue;
            }

            if (len < (int) (sizeof(line) - 1))
            {
                line[len++] = (char) ch;
            }
        }

        shutdown(sock, 0);
        close(sock);
        if (s_tcp_client_lock && xSemaphoreTake(s_tcp_client_lock, portMAX_DELAY) == pdTRUE)
        {
            if (s_tcp_client_fd == sock)
            {
                s_tcp_client_fd = -1;
            }
            xSemaphoreGive(s_tcp_client_lock);
        }
    }
}
