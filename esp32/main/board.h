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
 * Taken from the ESP32-S3-WROOM-1 pads on the PCB:
 *
 * FAN_PWM (both fans): IO21 (module pin 23)
 * FAN1_TACH:           IO38 (module pin 31)
 * FAN2_TACH:           IO14 (module pin 22)
 *
 * None of these collide with the ESP32-S3 native USB lines (IO19/IO20), the
 * strapping pins (IO0/3/45/46) or the module's flash and octal PSRAM
 * (IO26-37), so this pin map works unchanged on an ESP32-S3-DevKit-Lipo and on
 * the fan-controller PCB.
 */
#define BOARD_FAN_COUNT 2

#define BOARD_FAN_PWM_GPIO   21
#define BOARD_FAN1_TACH_GPIO 38
#define BOARD_FAN2_TACH_GPIO 14

/*
 * Wired DS18B20 probes (DFRobot DFR0198), one per JST-XH connector, each on
 * its own 1-Wire bus with a 4.7k pull-up to the filtered +3.3V_SENS rail and a
 * 100R series resistor. Taken from the ESP32-S3-WROOM-1 pads on the PCB:
 *
 * TEMP_CABINET (J5, module pin 34): IO41
 * TEMP_FRIDGE  (J3, module pin 39): IO1, the air the fans draw in
 */
#define BOARD_TEMP_CABINET_GPIO 41
#define BOARD_TEMP_INTAKE_GPIO  1

/*
 * +12V_SENSE (module pin 4): IO4, ADC1 channel 3. The fan rail comes in
 * through R21 100k to R22 27k to GND, with C19 100nF across R22, so 12V shows
 * up as 2.55V at the pin and the ADC tops out around 14.6V. A host that only
 * negotiates 5V over USB PD leaves the rail at about 1.06V.
 */
#define BOARD_12V_SENSE_GPIO         4
#define BOARD_12V_SENSE_R_TOP_OHM    100000
#define BOARD_12V_SENSE_R_BOTTOM_OHM 27000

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
