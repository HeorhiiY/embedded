#include "encoder.h"

#include <inttypes.h>
#include <stdlib.h>

#include "driver/pulse_cnt.h"
#include "esp_check.h"
#include "esp_log.h"

static const char* TAG = "encoder";

#define ENCODER_GLITCH_DEFAULT_NS 10000u /* ~10 us: plenty for a hand-turned knob */
#define ENCODER_ACCUM_DEFAULT 1024       /* wrap limit; must fit the 16-bit counter */

struct encoder_t {
  pcnt_unit_handle_t unit;
  pcnt_channel_handle_t ch_a;
  pcnt_channel_handle_t ch_b;
};

/* Teardown shared by the init error path and encoder_deinit(). Takes whatever was
 * built so far; unit must already be stopped/disabled if it was ever enabled. */
static void encoder_free(encoder_handle_t encoder) {
  if (encoder->ch_a) {
    pcnt_del_channel(encoder->ch_a);
  }
  if (encoder->ch_b) {
    pcnt_del_channel(encoder->ch_b);
  }
  if (encoder->unit) {
    pcnt_del_unit(encoder->unit);
  }
  free(encoder);
}

/* On any failure past the first allocation: undo everything and return the error. */
#define ENCODER_CLEANUP_ON_ERROR(x, enc, msg)                 \
  do {                                                        \
    esp_err_t err_rc_ = (x);                                  \
    if (err_rc_ != ESP_OK) {                                  \
      ESP_LOGE(TAG, "%s: %s", msg, esp_err_to_name(err_rc_)); \
      encoder_free(enc);                                      \
      return err_rc_;                                         \
    }                                                         \
  } while (0)

esp_err_t encoder_init(const encoder_config_t* cfg, encoder_handle_t* out) {
  ESP_RETURN_ON_FALSE(cfg && out, ESP_ERR_INVALID_ARG, TAG, "null arg");
  ESP_RETURN_ON_FALSE(cfg->gpio_a >= 0 && cfg->gpio_b >= 0, ESP_ERR_INVALID_ARG, TAG, "bad gpio");
  ESP_RETURN_ON_FALSE(cfg->gpio_a != cfg->gpio_b, ESP_ERR_INVALID_ARG, TAG,
                      "A and B are the same gpio");
  ESP_RETURN_ON_FALSE(cfg->accum_limit >= 0, ESP_ERR_INVALID_ARG, TAG, "negative accum_limit");

  uint32_t glitch_ns = cfg->glitch_ns ? cfg->glitch_ns : ENCODER_GLITCH_DEFAULT_NS;
  int limit = cfg->accum_limit ? cfg->accum_limit : ENCODER_ACCUM_DEFAULT;

  encoder_handle_t encoder = calloc(1, sizeof(struct encoder_t));
  ESP_RETURN_ON_FALSE(encoder, ESP_ERR_NO_MEM, TAG, "no mem");

  /* accum_count makes the driver add +-limit into a software total on every wrap,
   * so pcnt_unit_get_count() keeps reading a full position instead of a value
   * that folds back at the 16-bit counter's edge. It only works together with
   * watch points on both limits, which is what triggers that bookkeeping. */
  pcnt_unit_config_t unit_cfg = {
      .high_limit = limit,
      .low_limit = -limit,
      .flags.accum_count = true,
  };
  ENCODER_CLEANUP_ON_ERROR(pcnt_new_unit(&unit_cfg, &encoder->unit), encoder, "pcnt_new_unit");
  ENCODER_CLEANUP_ON_ERROR(pcnt_unit_add_watch_point(encoder->unit, limit), encoder,
                           "watch_point high");
  ENCODER_CLEANUP_ON_ERROR(pcnt_unit_add_watch_point(encoder->unit, -limit), encoder,
                           "watch_point low");

  /* Mechanical encoders bounce; without this a single detent reads as several. */
  pcnt_glitch_filter_config_t filter_cfg = {
      .max_glitch_ns = glitch_ns,
  };
  ENCODER_CLEANUP_ON_ERROR(pcnt_unit_set_glitch_filter(encoder->unit, &filter_cfg), encoder,
                           "glitch_filter");

  /* x4 decode: each channel counts both of its own edges, and the other channel's
   * level decides the sign. The two channels are mirror images of each other --
   * swapped edge actions -- which is what makes one turn direction count up and
   * the other count down. */
  pcnt_chan_config_t ch_a_cfg = {
      .edge_gpio_num = cfg->gpio_a,
      .level_gpio_num = cfg->gpio_b,
  };
  ENCODER_CLEANUP_ON_ERROR(pcnt_new_channel(encoder->unit, &ch_a_cfg, &encoder->ch_a), encoder,
                           "new_channel A");
  ENCODER_CLEANUP_ON_ERROR(
      pcnt_channel_set_edge_action(encoder->ch_a, PCNT_CHANNEL_EDGE_ACTION_DECREASE,
                                   PCNT_CHANNEL_EDGE_ACTION_INCREASE),
      encoder, "edge_action A");
  ENCODER_CLEANUP_ON_ERROR(
      pcnt_channel_set_level_action(encoder->ch_a, PCNT_CHANNEL_LEVEL_ACTION_KEEP,
                                    PCNT_CHANNEL_LEVEL_ACTION_INVERSE),
      encoder, "level_action A");

  pcnt_chan_config_t ch_b_cfg = {
      .edge_gpio_num = cfg->gpio_b,
      .level_gpio_num = cfg->gpio_a,
  };
  ENCODER_CLEANUP_ON_ERROR(pcnt_new_channel(encoder->unit, &ch_b_cfg, &encoder->ch_b), encoder,
                           "new_channel B");
  ENCODER_CLEANUP_ON_ERROR(
      pcnt_channel_set_edge_action(encoder->ch_b, PCNT_CHANNEL_EDGE_ACTION_INCREASE,
                                   PCNT_CHANNEL_EDGE_ACTION_DECREASE),
      encoder, "edge_action B");
  ENCODER_CLEANUP_ON_ERROR(
      pcnt_channel_set_level_action(encoder->ch_b, PCNT_CHANNEL_LEVEL_ACTION_KEEP,
                                    PCNT_CHANNEL_LEVEL_ACTION_INVERSE),
      encoder, "level_action B");

  ENCODER_CLEANUP_ON_ERROR(pcnt_unit_enable(encoder->unit), encoder, "unit_enable");
  ENCODER_CLEANUP_ON_ERROR(pcnt_unit_clear_count(encoder->unit), encoder, "clear_count");

  esp_err_t err = pcnt_unit_start(encoder->unit);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "unit_start: %s", esp_err_to_name(err));
    pcnt_unit_disable(encoder->unit);
    encoder_free(encoder);
    return err;
  }

  *out = encoder;
  ESP_LOGI(TAG, "A=GPIO%d B=GPIO%d, x4 decode, glitch filter %" PRIu32 " ns, wrap +-%d",
           cfg->gpio_a, cfg->gpio_b, glitch_ns, limit);
  return ESP_OK;
}

esp_err_t encoder_get_count(encoder_handle_t encoder, int* count) {
  ESP_RETURN_ON_FALSE(encoder && count, ESP_ERR_INVALID_ARG, TAG, "null arg");
  return pcnt_unit_get_count(encoder->unit, count);
}

esp_err_t encoder_reset(encoder_handle_t encoder) {
  ESP_RETURN_ON_FALSE(encoder, ESP_ERR_INVALID_ARG, TAG, "null handle");
  /* Clearing the hardware counter also drops the driver's accumulator. */
  return pcnt_unit_clear_count(encoder->unit);
}

esp_err_t encoder_deinit(encoder_handle_t encoder) {
  if (!encoder) {
    return ESP_OK;
  }
  /* The driver refuses to delete a running or enabled unit, so unwind in order. */
  pcnt_unit_stop(encoder->unit);
  pcnt_unit_disable(encoder->unit);
  encoder_free(encoder);
  return ESP_OK;
}
