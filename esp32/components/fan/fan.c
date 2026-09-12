#include "fan.h"

#include <stdlib.h>

#include "driver/gpio.h"
#include "driver/pulse_cnt.h"
#include "esp_timer.h"

#define FAN_TACH_LOW_LIMIT      (-1)
#define FAN_TACH_HIGH_LIMIT     (10000)
#define FAN_TACH_DEFAULT_PERIOD (1000)
#define FAN_PWM_RESOLUTION      LEDC_TIMER_10_BIT
#define FAN_PWM_MAX_DUTY        ((1u << 10) - 1u)

typedef struct fan_t
{
    ledc_timer_t          pwm_timer;
    ledc_channel_t        pwm_channel;
    bool                  pwm_inverted;
    uint8_t               duty_percent;
    pcnt_unit_handle_t    tach_unit;
    pcnt_channel_handle_t tach_channel;
    esp_timer_handle_t    tach_timer;
    uint8_t               tach_pulses_per_rev;
    uint32_t              tach_sample_ms;
    volatile uint32_t     rpm;
} fan_ctx_t;

static esp_err_t fan_configure_pwm(fan_ctx_t *ctx, const fan_config_t *config);
static esp_err_t fan_configure_tach(fan_ctx_t *ctx, const fan_config_t *config);
static void      fan_tach_sample(void *arg);
static void      fan_cleanup(fan_ctx_t *ctx);

esp_err_t fan_init(const fan_config_t *config, fan_handle_t *out_handle)
{
    esp_err_t  err;
    fan_ctx_t *ctx;

    if (!config || !out_handle)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (config->pwm_gpio_num < 0 || config->pwm_freq_hz == 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    *out_handle = NULL;
    ctx         = calloc(1, sizeof(fan_ctx_t));
    if (!ctx)
    {
        return ESP_ERR_NO_MEM;
    }

    ctx->pwm_timer           = config->pwm_timer;
    ctx->pwm_channel         = config->pwm_channel;
    ctx->pwm_inverted        = config->pwm_inverted;
    ctx->tach_pulses_per_rev = config->tach_pulses_per_rev ? config->tach_pulses_per_rev : 2;
    ctx->tach_sample_ms      = config->tach_sample_ms ? config->tach_sample_ms : FAN_TACH_DEFAULT_PERIOD;

    err = fan_configure_pwm(ctx, config);
    if (err != ESP_OK)
    {
        fan_cleanup(ctx);
        free(ctx);
        return err;
    }

    if (config->tach_gpio_num >= 0)
    {
        err = fan_configure_tach(ctx, config);
        if (err != ESP_OK)
        {
            fan_cleanup(ctx);
            free(ctx);
            return err;
        }
    }

    *out_handle = ctx;
    return ESP_OK;
}

esp_err_t fan_deinit(fan_handle_t handle)
{
    fan_ctx_t *ctx = handle;

    if (!handle)
    {
        return ESP_ERR_INVALID_ARG;
    }

    fan_cleanup(ctx);
    free(ctx);
    return ESP_OK;
}

esp_err_t fan_set_duty(fan_handle_t handle, uint8_t percent)
{
    fan_ctx_t *ctx = handle;
    esp_err_t  err;

    if (!handle)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (percent > 100)
    {
        percent = 100;
    }

    uint32_t duty = ((uint32_t) percent * FAN_PWM_MAX_DUTY) / 100u;
    if (ctx->pwm_inverted)
    {
        duty = FAN_PWM_MAX_DUTY - duty;
    }

    err = ledc_set_duty(LEDC_LOW_SPEED_MODE, ctx->pwm_channel, duty);
    if (err != ESP_OK)
    {
        return err;
    }

    err = ledc_update_duty(LEDC_LOW_SPEED_MODE, ctx->pwm_channel);
    if (err != ESP_OK)
    {
        return err;
    }

    ctx->duty_percent = percent;
    return ESP_OK;
}

esp_err_t fan_get_duty(fan_handle_t handle, uint8_t *percent)
{
    fan_ctx_t *ctx = handle;

    if (!handle || !percent)
    {
        return ESP_ERR_INVALID_ARG;
    }

    *percent = ctx->duty_percent;
    return ESP_OK;
}

esp_err_t fan_get_rpm(fan_handle_t handle, uint32_t *rpm)
{
    fan_ctx_t *ctx = handle;

    if (!handle || !rpm)
    {
        return ESP_ERR_INVALID_ARG;
    }

    *rpm = ctx->rpm;
    return ESP_OK;
}

bool fan_has_tach(fan_handle_t handle)
{
    fan_ctx_t *ctx = handle;

    return ctx != NULL && ctx->tach_unit != NULL;
}

static esp_err_t fan_configure_pwm(fan_ctx_t *ctx, const fan_config_t *config)
{
    esp_err_t err;

    ledc_timer_config_t timer_config = {
        .speed_mode      = LEDC_LOW_SPEED_MODE,
        .duty_resolution = FAN_PWM_RESOLUTION,
        .timer_num       = config->pwm_timer,
        .freq_hz         = config->pwm_freq_hz,
        .clk_cfg         = LEDC_AUTO_CLK,
    };

    err = ledc_timer_config(&timer_config);
    if (err != ESP_OK)
    {
        return err;
    }

    ledc_channel_config_t channel_config = {
        .gpio_num   = config->pwm_gpio_num,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel    = config->pwm_channel,
        .intr_type  = LEDC_INTR_DISABLE,
        .timer_sel  = config->pwm_timer,
        .duty       = ctx->pwm_inverted ? FAN_PWM_MAX_DUTY : 0,
        .hpoint     = 0,
    };

    return ledc_channel_config(&channel_config);
}

static esp_err_t fan_configure_tach(fan_ctx_t *ctx, const fan_config_t *config)
{
    esp_err_t err;

    pcnt_unit_config_t unit_config = {
        .low_limit  = FAN_TACH_LOW_LIMIT,
        .high_limit = FAN_TACH_HIGH_LIMIT,
    };

    err = pcnt_new_unit(&unit_config, &ctx->tach_unit);
    if (err != ESP_OK)
    {
        return err;
    }

    if (config->tach_glitch_filter_ns > 0)
    {
        pcnt_glitch_filter_config_t filter_config = {
            .max_glitch_ns = config->tach_glitch_filter_ns,
        };
        err = pcnt_unit_set_glitch_filter(ctx->tach_unit, &filter_config);
        if (err != ESP_OK)
        {
            return err;
        }
    }

    pcnt_chan_config_t chan_config = {
        .edge_gpio_num  = config->tach_gpio_num,
        .level_gpio_num = -1,
    };

    err = pcnt_new_channel(ctx->tach_unit, &chan_config, &ctx->tach_channel);
    if (err != ESP_OK)
    {
        return err;
    }

    // The tachometer is an open collector output, count one edge per pulse only
    err = pcnt_channel_set_edge_action(ctx->tach_channel, PCNT_CHANNEL_EDGE_ACTION_INCREASE,
                                       PCNT_CHANNEL_EDGE_ACTION_HOLD);
    if (err != ESP_OK)
    {
        return err;
    }

    err = pcnt_channel_set_level_action(ctx->tach_channel, PCNT_CHANNEL_LEVEL_ACTION_KEEP,
                                        PCNT_CHANNEL_LEVEL_ACTION_KEEP);
    if (err != ESP_OK)
    {
        return err;
    }

    if (config->tach_pull_up_enable)
    {
        // The PCB has an external pull-up, this keeps the input defined on a bare devkit
        err = gpio_set_pull_mode(config->tach_gpio_num, GPIO_PULLUP_ONLY);
        if (err != ESP_OK)
        {
            return err;
        }
    }

    err = pcnt_unit_enable(ctx->tach_unit);
    if (err != ESP_OK)
    {
        return err;
    }

    err = pcnt_unit_clear_count(ctx->tach_unit);
    if (err != ESP_OK)
    {
        return err;
    }

    err = pcnt_unit_start(ctx->tach_unit);
    if (err != ESP_OK)
    {
        return err;
    }

    const esp_timer_create_args_t timer_args = {
        .callback = fan_tach_sample,
        .arg      = ctx,
        .name     = "fan_tach",
    };

    err = esp_timer_create(&timer_args, &ctx->tach_timer);
    if (err != ESP_OK)
    {
        return err;
    }

    return esp_timer_start_periodic(ctx->tach_timer, (uint64_t) ctx->tach_sample_ms * 1000u);
}

static void fan_tach_sample(void *arg)
{
    fan_ctx_t *ctx   = arg;
    int        count = 0;

    if (pcnt_unit_get_count(ctx->tach_unit, &count) != ESP_OK)
    {
        return;
    }

    if (pcnt_unit_clear_count(ctx->tach_unit) != ESP_OK)
    {
        return;
    }

    if (count < 0)
    {
        count = 0;
    }

    // pulses per interval -> pulses per minute -> revolutions per minute
    uint64_t pulses_per_minute = ((uint64_t) count * 60000u) / ctx->tach_sample_ms;
    ctx->rpm                   = (uint32_t) (pulses_per_minute / ctx->tach_pulses_per_rev);
}

static void fan_cleanup(fan_ctx_t *ctx)
{
    if (!ctx)
    {
        return;
    }

    if (ctx->tach_timer)
    {
        esp_timer_stop(ctx->tach_timer);
        esp_timer_delete(ctx->tach_timer);
        ctx->tach_timer = NULL;
    }

    if (ctx->tach_unit)
    {
        pcnt_unit_stop(ctx->tach_unit);
        pcnt_unit_disable(ctx->tach_unit);
    }

    if (ctx->tach_channel)
    {
        pcnt_del_channel(ctx->tach_channel);
        ctx->tach_channel = NULL;
    }

    if (ctx->tach_unit)
    {
        pcnt_del_unit(ctx->tach_unit);
        ctx->tach_unit = NULL;
    }

    ledc_stop(LEDC_LOW_SPEED_MODE, ctx->pwm_channel, ctx->pwm_inverted ? 1 : 0);
}
