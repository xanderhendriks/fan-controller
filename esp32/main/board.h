#pragma once

#include "fan.h"

/*
 * Fan connections as drawn on the fan-controller schematic. One shared PWM
 * output feeds both fan headers through a 74LVC2G07 open-drain buffer, so the
 * control signal is not inverted and both fans always run at the same speed.
 * Each fan reports back on its own tachometer, which returns through a 1k
 * series resistor to a node with a 10k pull-up to 3V3 and a 1nF filter
 * capacitor.
 *
 * FAN_PWM (both fans): IO9
 * FAN1_TACH:           IO10
 * FAN2_TACH:           IO11
 *
 * None of these collide with the USB-JTAG lines on an ESP32-C6-DevKitC-1
 * (IO12/IO13), so this pin map works unchanged on the devkit and on the
 * fan-controller PCB.
 */
#define BOARD_FAN_COUNT 2

#define BOARD_FAN_PWM_GPIO   9
#define BOARD_FAN1_TACH_GPIO 10
#define BOARD_FAN2_TACH_GPIO 11

/* Intel 4-wire fan specification */
#define BOARD_FAN_PWM_FREQ_HZ 25000

/* A standard PC fan emits two tachometer pulses per revolution */
#define BOARD_FAN_PULSES_PER_REV 2

static const fan_pwm_config_t board_fan_pwm_config = {
    .gpio_num = BOARD_FAN_PWM_GPIO,
    .timer    = LEDC_TIMER_0,
    .channel  = LEDC_CHANNEL_0,
    .freq_hz  = BOARD_FAN_PWM_FREQ_HZ,
    .inverted = false,
};

static const fan_tach_config_t board_fan_tach_config[BOARD_FAN_COUNT] = {
    {
        .gpio_num         = BOARD_FAN1_TACH_GPIO,
        .pulses_per_rev   = BOARD_FAN_PULSES_PER_REV,
        .pull_up_enable   = true,
        .sample_ms        = 1000,
        .glitch_filter_ns = 1000,
    },
    {
        .gpio_num         = BOARD_FAN2_TACH_GPIO,
        .pulses_per_rev   = BOARD_FAN_PULSES_PER_REV,
        .pull_up_enable   = true,
        .sample_ms        = 1000,
        .glitch_filter_ns = 1000,
    },
};
