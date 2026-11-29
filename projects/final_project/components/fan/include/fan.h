#pragma once

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Opaque handle to a single fan instance. */
typedef struct fan_t *fan_handle_t;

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
 * always speaks plain "fan power": 0 = off, 100 = full blast.
 *
 * @param cfg  Configuration; pwm_gpio must be a valid GPIO.
 * @param out  Receives the fan handle on success.
 * @return ESP_OK, or an error from the LEDC/GPIO drivers / ESP_ERR_NO_MEM.
 */
esp_err_t fan_init(const fan_config_t *cfg, fan_handle_t *out);

/**
 * Set fan power.
 *
 * @param fan      Handle from fan_init().
 * @param percent  0 = off .. 100 = full. Values above 100 are clamped.
 */
esp_err_t fan_set_power(fan_handle_t fan, uint8_t percent);

/** Read back the last power set, in percent (0..100). */
esp_err_t fan_get_power(fan_handle_t fan, uint8_t *percent);

/** Stop the fan (leaves it OFF) and release its resources. */
esp_err_t fan_deinit(fan_handle_t fan);

#ifdef __cplusplus
}
#endif
