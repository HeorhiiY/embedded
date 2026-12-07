#include "fan.h"

#include <inttypes.h>
#include <stdlib.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "fan";

#define FAN_PWM_DEFAULT_HZ 25000u             /* 4-wire spec: ~25 kHz */
#define FAN_DUTY_RES       ((ledc_timer_bit_t)FAN_DUTY_BITS) /* see fan.h */

/* ESP32-S3 has only the low-speed LEDC mode. One fan => fixed timer/channel. */
#define FAN_SPEED_MODE LEDC_LOW_SPEED_MODE
#define FAN_TIMER      LEDC_TIMER_0
#define FAN_CHANNEL    LEDC_CHANNEL_0

struct fan_t {
    ledc_mode_t    mode;
    ledc_channel_t channel;
    uint32_t       duty; /* last fan duty set, 0..FAN_DUTY_MAX (before inversion) */
};

esp_err_t fan_init(const fan_config_t *cfg, fan_handle_t *out)
{
    ESP_RETURN_ON_FALSE(cfg && out, ESP_ERR_INVALID_ARG, TAG, "null arg");
    ESP_RETURN_ON_FALSE(cfg->pwm_gpio >= 0, ESP_ERR_INVALID_ARG, TAG, "bad gpio");

    /* The fan PWM line is driven through an INVERTING transistor: ESP pin high =>
     * transistor pulls the fan's PWM pin low => fan OFF. So "pin high" means OFF.
     *
     * Before LEDC takes over the pad, drive the pin high (fan off) and enable the
     * internal pull-up, so that whenever the pad is configured but not actively
     * driven it idles at "fan off" rather than the transistor's natural "fan full".
     *
     * CAVEAT: the internal pull-up is disabled during power-on/reset (the pad is
     * hi-Z until firmware runs), so it does NOT stop the fan running full during
     * boot or right after a reset -- only an EXTERNAL pull-up on this line would. */
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << cfg->pwm_gpio,
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "gpio_config");
    gpio_set_level(cfg->pwm_gpio, 1); /* fan off (inverted) */

    uint32_t freq = cfg->pwm_freq_hz ? cfg->pwm_freq_hz : FAN_PWM_DEFAULT_HZ;

    ledc_timer_config_t tcfg = {
        .speed_mode      = FAN_SPEED_MODE,
        .timer_num       = FAN_TIMER,
        .duty_resolution = FAN_DUTY_RES,
        .freq_hz         = freq,
        .clk_cfg         = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&tcfg), TAG, "ledc_timer");

    /* duty = FAN_DUTY_MAX -> pad constant high -> fan OFF (see invert note). */
    ledc_channel_config_t ccfg = {
        .gpio_num   = cfg->pwm_gpio,
        .speed_mode = FAN_SPEED_MODE,
        .channel    = FAN_CHANNEL,
        .timer_sel  = FAN_TIMER,
        .intr_type  = LEDC_INTR_DISABLE,
        .duty       = FAN_DUTY_MAX,
        .hpoint     = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&ccfg), TAG, "ledc_channel");

    fan_handle_t fan = calloc(1, sizeof(struct fan_t));
    ESP_RETURN_ON_FALSE(fan, ESP_ERR_NO_MEM, TAG, "no mem");
    fan->mode    = FAN_SPEED_MODE;
    fan->channel = FAN_CHANNEL;
    fan->duty    = 0;

    *out = fan;
    ESP_LOGI(TAG, "fan on GPIO%d @ %" PRIu32 " Hz (starts off)", cfg->pwm_gpio, freq);
    return ESP_OK;
}

esp_err_t fan_set_duty(fan_handle_t fan, uint32_t duty)
{
    ESP_RETURN_ON_FALSE(fan, ESP_ERR_INVALID_ARG, TAG, "null handle");
    if (duty > FAN_DUTY_MAX) {
        duty = FAN_DUTY_MAX;
    }

    /* INVERT: the transistor flips the signal, so drive the complement. */
    uint32_t esp_duty = FAN_DUTY_MAX - duty;

    ESP_RETURN_ON_ERROR(ledc_set_duty(fan->mode, fan->channel, esp_duty), TAG, "set_duty");
    ESP_RETURN_ON_ERROR(ledc_update_duty(fan->mode, fan->channel), TAG, "update_duty");
    fan->duty = duty;
    return ESP_OK;
}

esp_err_t fan_get_duty(fan_handle_t fan, uint32_t *duty)
{
    ESP_RETURN_ON_FALSE(fan && duty, ESP_ERR_INVALID_ARG, TAG, "null arg");
    *duty = fan->duty;
    return ESP_OK;
}

esp_err_t fan_deinit(fan_handle_t fan)
{
    if (!fan) {
        return ESP_OK;
    }
    /* Idle the pad HIGH so the fan ends up OFF (inverted). */
    ledc_stop(fan->mode, fan->channel, 1);
    free(fan);
    return ESP_OK;
}
