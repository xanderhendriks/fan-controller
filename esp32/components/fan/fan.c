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

typedef struct fan_pwm_t
{
    ledc_timer_t   timer;
    ledc_channel_t channel;
    bool           inverted;
    uint8_t        duty_percent;
} fan_pwm_ctx_t;

typedef struct fan_tach_t
{
    pcnt_unit_handle_t    unit;
    pcnt_channel_handle_t channel;
    esp_timer_handle_t    timer;
    uint8_t               pulses_per_rev;
    uint32_t              sample_ms;
    volatile uint32_t     rpm;
} fan_tach_ctx_t;

static void fan_tach_sample(void *arg);
static void fan_tach_cleanup(fan_tach_ctx_t *ctx);

esp_err_t fan_pwm_init(const fan_pwm_config_t *config, fan_pwm_handle_t *out_handle)
{
    esp_err_t      err;
    fan_pwm_ctx_t *ctx;

    if (!config || !out_handle)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (config->gpio_num < 0 || config->freq_hz == 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    *out_handle = NULL;
    ctx         = calloc(1, sizeof(fan_pwm_ctx_t));
    if (!ctx)
    {
        return ESP_ERR_NO_MEM;
    }

    ctx->timer    = config->timer;
    ctx->channel  = config->channel;
    ctx->inverted = config->inverted;

    ledc_timer_config_t timer_config = {
        .speed_mode      = LEDC_LOW_SPEED_MODE,
        .duty_resolution = FAN_PWM_RESOLUTION,
        .timer_num       = config->timer,
        .freq_hz         = config->freq_hz,
        .clk_cfg         = LEDC_AUTO_CLK,
    };

    err = ledc_timer_config(&timer_config);
    if (err != ESP_OK)
    {
        free(ctx);
        return err;
    }

    ledc_channel_config_t channel_config = {
        .gpio_num   = config->gpio_num,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel    = config->channel,
        .intr_type  = LEDC_INTR_DISABLE,
        .timer_sel  = config->timer,
        .duty       = config->inverted ? FAN_PWM_MAX_DUTY : 0,
        .hpoint     = 0,
    };

    err = ledc_channel_config(&channel_config);
    if (err != ESP_OK)
    {
        free(ctx);
        return err;
    }

    *out_handle = ctx;
    return ESP_OK;
}

esp_err_t fan_pwm_deinit(fan_pwm_handle_t handle)
{
    fan_pwm_ctx_t *ctx = handle;

    if (!handle)
    {
        return ESP_ERR_INVALID_ARG;
    }

    ledc_stop(LEDC_LOW_SPEED_MODE, ctx->channel, ctx->inverted ? 1 : 0);
    free(ctx);
    return ESP_OK;
}

esp_err_t fan_pwm_set_duty(fan_pwm_handle_t handle, uint8_t percent)
{
    fan_pwm_ctx_t *ctx = handle;
    esp_err_t      err;

    if (!handle)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (percent > 100)
    {
        percent = 100;
    }

    uint32_t duty = ((uint32_t) percent * FAN_PWM_MAX_DUTY) / 100u;
    if (ctx->inverted)
    {
        duty = FAN_PWM_MAX_DUTY - duty;
    }

    err = ledc_set_duty(LEDC_LOW_SPEED_MODE, ctx->channel, duty);
    if (err != ESP_OK)
    {
        return err;
    }

    err = ledc_update_duty(LEDC_LOW_SPEED_MODE, ctx->channel);
    if (err != ESP_OK)
    {
        return err;
    }

    ctx->duty_percent = percent;
    return ESP_OK;
}

esp_err_t fan_pwm_get_duty(fan_pwm_handle_t handle, uint8_t *percent)
{
    fan_pwm_ctx_t *ctx = handle;

    if (!handle || !percent)
    {
        return ESP_ERR_INVALID_ARG;
    }

    *percent = ctx->duty_percent;
    return ESP_OK;
}

esp_err_t fan_tach_init(const fan_tach_config_t *config, fan_tach_handle_t *out_handle)
{
    esp_err_t       err;
    fan_tach_ctx_t *ctx;

    if (!config || !out_handle)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (config->gpio_num < 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    *out_handle = NULL;
    ctx         = calloc(1, sizeof(fan_tach_ctx_t));
    if (!ctx)
    {
        return ESP_ERR_NO_MEM;
    }

    ctx->pulses_per_rev = config->pulses_per_rev ? config->pulses_per_rev : 2;
    ctx->sample_ms      = config->sample_ms ? config->sample_ms : FAN_TACH_DEFAULT_PERIOD;

    pcnt_unit_config_t unit_config = {
        .low_limit  = FAN_TACH_LOW_LIMIT,
        .high_limit = FAN_TACH_HIGH_LIMIT,
    };

    err = pcnt_new_unit(&unit_config, &ctx->unit);
    if (err != ESP_OK)
    {
        fan_tach_cleanup(ctx);
        free(ctx);
        return err;
    }

    if (config->glitch_filter_ns > 0)
    {
        pcnt_glitch_filter_config_t filter_config = {
            .max_glitch_ns = config->glitch_filter_ns,
        };
        err = pcnt_unit_set_glitch_filter(ctx->unit, &filter_config);
        if (err != ESP_OK)
        {
            fan_tach_cleanup(ctx);
            free(ctx);
            return err;
        }
    }

    pcnt_chan_config_t chan_config = {
        .edge_gpio_num  = config->gpio_num,
        .level_gpio_num = -1,
    };

    err = pcnt_new_channel(ctx->unit, &chan_config, &ctx->channel);
    if (err != ESP_OK)
    {
        fan_tach_cleanup(ctx);
        free(ctx);
        return err;
    }

    // The tachometer is an open collector output, count one edge per pulse only
    err = pcnt_channel_set_edge_action(ctx->channel, PCNT_CHANNEL_EDGE_ACTION_INCREASE,
                                       PCNT_CHANNEL_EDGE_ACTION_HOLD);
    if (err != ESP_OK)
    {
        fan_tach_cleanup(ctx);
        free(ctx);
        return err;
    }

    err = pcnt_channel_set_level_action(ctx->channel, PCNT_CHANNEL_LEVEL_ACTION_KEEP,
                                        PCNT_CHANNEL_LEVEL_ACTION_KEEP);
    if (err != ESP_OK)
    {
        fan_tach_cleanup(ctx);
        free(ctx);
        return err;
    }

    if (config->pull_up_enable)
    {
        // The PCB has an external pull-up, this keeps the input defined on a bare devkit
        err = gpio_set_pull_mode(config->gpio_num, GPIO_PULLUP_ONLY);
        if (err != ESP_OK)
        {
            fan_tach_cleanup(ctx);
            free(ctx);
            return err;
        }
    }

    err = pcnt_unit_enable(ctx->unit);
    if (err != ESP_OK)
    {
        fan_tach_cleanup(ctx);
        free(ctx);
        return err;
    }

    err = pcnt_unit_clear_count(ctx->unit);
    if (err != ESP_OK)
    {
        fan_tach_cleanup(ctx);
        free(ctx);
        return err;
    }

    err = pcnt_unit_start(ctx->unit);
    if (err != ESP_OK)
    {
        fan_tach_cleanup(ctx);
        free(ctx);
        return err;
    }

    const esp_timer_create_args_t timer_args = {
        .callback = fan_tach_sample,
        .arg      = ctx,
        .name     = "fan_tach",
    };

    err = esp_timer_create(&timer_args, &ctx->timer);
    if (err != ESP_OK)
    {
        fan_tach_cleanup(ctx);
        free(ctx);
        return err;
    }

    err = esp_timer_start_periodic(ctx->timer, (uint64_t) ctx->sample_ms * 1000u);
    if (err != ESP_OK)
    {
        fan_tach_cleanup(ctx);
        free(ctx);
        return err;
    }

    *out_handle = ctx;
    return ESP_OK;
}

esp_err_t fan_tach_deinit(fan_tach_handle_t handle)
{
    fan_tach_ctx_t *ctx = handle;

    if (!handle)
    {
        return ESP_ERR_INVALID_ARG;
    }

    fan_tach_cleanup(ctx);
    free(ctx);
    return ESP_OK;
}

esp_err_t fan_tach_get_rpm(fan_tach_handle_t handle, uint32_t *rpm)
{
    fan_tach_ctx_t *ctx = handle;

    if (!handle || !rpm)
    {
        return ESP_ERR_INVALID_ARG;
    }

    *rpm = ctx->rpm;
    return ESP_OK;
}

static void fan_tach_sample(void *arg)
{
    fan_tach_ctx_t *ctx   = arg;
    int             count = 0;

    if (pcnt_unit_get_count(ctx->unit, &count) != ESP_OK)
    {
        return;
    }

    if (pcnt_unit_clear_count(ctx->unit) != ESP_OK)
    {
        return;
    }

    if (count < 0)
    {
        count = 0;
    }

    // pulses per interval -> pulses per minute -> revolutions per minute
    uint64_t pulses_per_minute = ((uint64_t) count * 60000u) / ctx->sample_ms;
    ctx->rpm                   = (uint32_t) (pulses_per_minute / ctx->pulses_per_rev);
}

static void fan_tach_cleanup(fan_tach_ctx_t *ctx)
{
    if (!ctx)
    {
        return;
    }

    if (ctx->timer)
    {
        esp_timer_stop(ctx->timer);
        esp_timer_delete(ctx->timer);
        ctx->timer = NULL;
    }

    if (ctx->unit)
    {
        pcnt_unit_stop(ctx->unit);
        pcnt_unit_disable(ctx->unit);
    }

    if (ctx->channel)
    {
        pcnt_del_channel(ctx->channel);
        ctx->channel = NULL;
    }

    if (ctx->unit)
    {
        pcnt_del_unit(ctx->unit);
        ctx->unit = NULL;
    }
}
