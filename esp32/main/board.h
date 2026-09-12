#pragma once

#include "fan.h"

/*
 * Fan connections as drawn on the fan-controller schematic. The MCU drives each
 * fan through a 74LVC2G07 open-drain buffer, so the PWM signal is not inverted.
 * The tachometer returns through a 1k series resistor to a node with a 10k
 * pull-up to 3V3 and a 1nF filter capacitor.
 *
 * FAN1: PWM on IO9,  tachometer on IO10
 * FAN2: PWM on IO12, tachometer on IO13
 *
 * BOARD_FAN_COUNT is 1 while the firmware is being tested on an
 * ESP32-C6-DevKitC-1, where IO12/IO13 are the USB D-/D+ lines of the built-in
 * USB-JTAG bridge and must be left alone. Raise it to 2 when running on the
 * fan-controller PCB.
 */
#define BOARD_FAN_COUNT 1

#define BOARD_FAN1_PWM_GPIO  9
#define BOARD_FAN1_TACH_GPIO 10
#define BOARD_FAN2_PWM_GPIO  12
#define BOARD_FAN2_TACH_GPIO 13

/* Intel 4-wire fan specification */
#define BOARD_FAN_PWM_FREQ_HZ 25000

/* A standard PC fan emits two tachometer pulses per revolution */
#define BOARD_FAN_PULSES_PER_REV 2

static const fan_config_t board_fan_config[] = {
    {
        .pwm_gpio_num          = BOARD_FAN1_PWM_GPIO,
        .tach_gpio_num         = BOARD_FAN1_TACH_GPIO,
        .pwm_timer             = LEDC_TIMER_0,
        .pwm_channel           = LEDC_CHANNEL_0,
        .pwm_freq_hz           = BOARD_FAN_PWM_FREQ_HZ,
        .pwm_inverted          = false,
        .tach_pulses_per_rev   = BOARD_FAN_PULSES_PER_REV,
        .tach_pull_up_enable   = true,
        .tach_sample_ms        = 1000,
        .tach_glitch_filter_ns = 1000,
    },
    {
        .pwm_gpio_num          = BOARD_FAN2_PWM_GPIO,
        .tach_gpio_num         = BOARD_FAN2_TACH_GPIO,
        .pwm_timer             = LEDC_TIMER_0,
        .pwm_channel           = LEDC_CHANNEL_1,
        .pwm_freq_hz           = BOARD_FAN_PWM_FREQ_HZ,
        .pwm_inverted          = false,
        .tach_pulses_per_rev   = BOARD_FAN_PULSES_PER_REV,
        .tach_pull_up_enable   = true,
        .tach_sample_ms        = 1000,
        .tach_glitch_filter_ns = 1000,
    },
};
