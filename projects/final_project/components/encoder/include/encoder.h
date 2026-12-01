#pragma once

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Opaque handle to a single rotary-encoder instance. */
typedef struct encoder_t* encoder_handle_t;

/** Configuration for one incremental quadrature (A/B) encoder. */
typedef struct {
  int gpio_a;         /**< GPIO for channel A. */
  int gpio_b;         /**< GPIO for channel B. */
  uint32_t glitch_ns; /**< Pulses shorter than this are ignored; 0 => default 10 us. */
  int accum_limit;    /**< Hardware counter wrap limit, +-; 0 => default 1024. */
} encoder_config_t;

/**
 * Initialise an encoder on the given pin pair and start counting from 0.
 *
 * Claims one PCNT unit set up for x4 quadrature decode: both edges of both
 * channels are counted, so direction falls out of the A/B phase relation and no
 * separate direction pin is needed. One detent of a typical detented encoder is
 * therefore 4 counts.
 *
 * The hardware counter is only 16-bit, so it is made to wrap at +-accum_limit
 * with the driver's hardware accumulator enabled: each wrap is added into a
 * software total and encoder_get_count() returns that accumulated position.
 * Spinning faster than accum_limit counts between two wrap interrupts would
 * still lose a turn, so the limit trades interrupt rate against headroom.
 *
 * @param cfg  Configuration; gpio_a and gpio_b must be valid, distinct GPIOs.
 * @param out  Receives the encoder handle on success.
 * @return ESP_OK, or an error from the PCNT driver / ESP_ERR_NO_MEM.
 */
esp_err_t encoder_init(const encoder_config_t* cfg, encoder_handle_t* out);

/**
 * Read the current position, in x4 counts, relative to the last reset.
 *
 * Counts up one way and down the other, so the value is signed and may go
 * negative. Divide by 4 for detents.
 *
 * @param encoder  Handle from encoder_init().
 * @param count    Receives the accumulated count.
 */
esp_err_t encoder_get_count(encoder_handle_t encoder, int* count);

/** Zero the position (hardware counter and accumulator both). */
esp_err_t encoder_reset(encoder_handle_t encoder);

/** Stop the encoder and release its PCNT unit, channels and GPIOs. */
esp_err_t encoder_deinit(encoder_handle_t encoder);

#ifdef __cplusplus
}
#endif
