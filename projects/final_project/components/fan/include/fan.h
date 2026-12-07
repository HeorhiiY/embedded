#pragma once

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Opaque handle to a single fan instance. */
typedef struct fan_t *fan_handle_t;

/**
 * Fan duty is given in raw LEDC ticks: 0 = off .. FAN_DUTY_MAX = full blast.
 *
 * 11 bits is the finest LEDC can do at the default 25 kHz: the 80 MHz APB clock
 * gives 3200 counts per period, and the resolution must be a power of two below
 * that. (It also caps pwm_freq_hz at ~39 kHz; above that the timer config fails.)
 */
#define FAN_DUTY_BITS 11
#define FAN_DUTY_MAX  (1u << FAN_DUTY_BITS) /* 2048 = full power (constant level) */

/** Configuration for one 4-wire PWM ("Intel 4-wire") fan. */
typedef struct {
    int      pwm_gpio;     /**< GPIO driving the fan PWM line (through the transistor). */
    uint32_t pwm_freq_hz;  /**< PWM frequency; 0 => default 25 kHz (4-wire spec). */
} fan_config_t;

/**
 * Initialise a fan on the given GPIO and leave it OFF.
 *
 * Sets up an LEDC timer + channel for 25 kHz PWM.
 *
 * NOTE: the PWM line is driven through an INVERTING transistor (ESP pin high =>
 * fan PWM pin low). The duty is complemented internally, so the public API here
 * always speaks plain fan duty: 0 = off, FAN_DUTY_MAX = full blast.
 *
 * @param cfg  Configuration; pwm_gpio must be a valid GPIO.
 * @param out  Receives the fan handle on success.
 * @return ESP_OK, or an error from the LEDC/GPIO drivers / ESP_ERR_NO_MEM.
 */
esp_err_t fan_init(const fan_config_t *cfg, fan_handle_t *out);

/**
 * Set fan duty.
 *
 * @param fan   Handle from fan_init().
 * @param duty  Raw LEDC ticks, 0 = off .. FAN_DUTY_MAX = full. Larger values are clamped.
 */
esp_err_t fan_set_duty(fan_handle_t fan, uint32_t duty);

/** Read back the last duty set, in raw ticks (0..FAN_DUTY_MAX). */
esp_err_t fan_get_duty(fan_handle_t fan, uint32_t *duty);

/** Stop the fan (leaves it OFF) and release its resources. */
esp_err_t fan_deinit(fan_handle_t fan);

#ifdef __cplusplus
}
#endif
