#include "tests.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "driver/gpio.h"
#include "VL53L1X_api.h"
#include "VL53L1X_calibration.h"
#include "esp_log.h"
#include "config.h"
#include "fan.h"
#include "encoder.h"

#define DEV 0x52   // ULD passes the 8-bit address; ignored by our platform layer

// Distance -> fan power: closer hand blows harder.
// >= FAN_FAR_MM => off, <= FAN_NEAR_MM => full, linear in between. Tune to taste.
#define FAN_NEAR_MM 50
#define FAN_FAR_MM  400

static uint8_t distance_to_percent(uint16_t mm) {
    if (mm <= FAN_NEAR_MM) return 100;
    if (mm >= FAN_FAR_MM)  return 0;
    return (uint8_t)(100u * (FAN_FAR_MM - mm) / (FAN_FAR_MM - FAN_NEAR_MM));
}

#define TRANSISTOR_GPIO GPIO_NUM_16

void test_distance_sensor(void) {
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0, .sda_io_num = I2C_SDA_GPIO, .scl_io_num = I2C_SCL_GPIO ,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus));

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x29, .scl_speed_hz = 400000,
    };
    i2c_master_dev_handle_t tof;
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &dev_cfg, &tof));
    vl53l1_platform_init(tof);

    fan_handle_t fan;
    ESP_ERROR_CHECK(fan_init(&(fan_config_t){ .pwm_gpio = FAN_PWM_GPIO }, &fan));

    uint8_t booted = 0;
    while (!booted) { VL53L1X_BootState(DEV, &booted); vTaskDelay(pdMS_TO_TICKS(2)); }

    VL53L1X_SensorInit(DEV);
    VL53L1X_SetDistanceMode(DEV, 1);          // 1 = short, 2 = long
    VL53L1X_SetTimingBudgetInMs(DEV, 33);
    VL53L1X_SetInterMeasurementInMs(DEV, 33);
    VL53L1X_StartRanging(DEV);

    while (1) {
        uint8_t ready = 0, status;
        uint16_t mm;
        while (!ready) { VL53L1X_CheckForDataReady(DEV, &ready); vTaskDelay(1); }
        VL53L1X_GetRangeStatus(DEV, &status);
        VL53L1X_GetDistance(DEV, &mm);
        VL53L1X_ClearInterrupt(DEV);

        uint8_t power = distance_to_percent(mm);
        fan_set_power(fan, power);
        ESP_LOGI("tof", "%u mm (status %u) -> fan %u%%", mm, status, power);
    }
}

void test_transistor(void) {
    gpio_set_direction(TRANSISTOR_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(TRANSISTOR_GPIO, 1);
}

// Set a power level, log it, and hold for 10 s.
static void fan_hold(fan_handle_t fan, uint8_t percent) {
    fan_set_power(fan, percent);
    ESP_LOGI("fan", "power %u%%", percent);
    vTaskDelay(pdMS_TO_TICKS(10000));
}

// Sweep the fan 75..90 by 1 and back, holding each step 10 s. Repeats.
void test_fan(void) {
    fan_handle_t fan;
    ESP_ERROR_CHECK(fan_init(&(fan_config_t){ .pwm_gpio = FAN_PWM_GPIO }, &fan));

    while (1) {
        for (int p = 90; p <= 100; p++) fan_hold(fan, p);   // up
        for (int p = 99; p >= 91; p--) fan_hold(fan, p);   // and back (75/90 held by the up-sweep)
    }
}

// Hold the given fan power for 5 s, printing the sensor distance every 0.5 s.
static void fan_step_with_distance(fan_handle_t fan, uint8_t percent) {
    fan_set_power(fan, percent);
    for (int i = 0; i < 10; i++) {            // 10 x 0.5 s = 5 s
        uint8_t ready = 0, status;
        uint16_t mm;
        while (!ready) { VL53L1X_CheckForDataReady(DEV, &ready); vTaskDelay(1); }
        VL53L1X_GetRangeStatus(DEV, &status);
        VL53L1X_GetDistance(DEV, &mm);
        VL53L1X_ClearInterrupt(DEV);
        ESP_LOGI("fan+dist", "fan %u%% | %u mm (status %u)", percent, mm, status);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

// Sweep the fan 85..100 by 1 and back, 5 s per step.
// Prints the sensor distance every 0.5 s throughout. Repeats.
void test_fan_and_distance(void) {
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0, .sda_io_num = I2C_SDA_GPIO, .scl_io_num = I2C_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus));

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x29, .scl_speed_hz = 400000,
    };
    i2c_master_dev_handle_t tof;
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &dev_cfg, &tof));
    vl53l1_platform_init(tof);

    fan_handle_t fan;
    ESP_ERROR_CHECK(fan_init(&(fan_config_t){ .pwm_gpio = FAN_PWM_GPIO }, &fan));

    uint8_t booted = 0;
    while (!booted) { VL53L1X_BootState(DEV, &booted); vTaskDelay(pdMS_TO_TICKS(2)); }
    VL53L1X_SensorInit(DEV);
    VL53L1X_SetDistanceMode(DEV, 1);          // 1 = short, 2 = long
    VL53L1X_SetTimingBudgetInMs(DEV, 33);
    VL53L1X_SetInterMeasurementInMs(DEV, 33);
    VL53L1X_StartRanging(DEV);

    while (1) {
        for (int p = 85; p <= 100; p++) fan_step_with_distance(fan, p);   // up
        for (int p = 99; p >= 86; p--) fan_step_with_distance(fan, p);    // and back
    }
}

// Print the encoder position every 100 ms, and the detent count with it.
void test_encoder(void) {
    encoder_handle_t enc;
    ESP_ERROR_CHECK(encoder_init(&(encoder_config_t){ .gpio_a = ENCODER_A_GPIO,
                                                      .gpio_b = ENCODER_B_GPIO }, &enc));

    while (1) {
        int count = 0;
        ESP_ERROR_CHECK(encoder_get_count(enc, &count));
        ESP_LOGI("encoder", "count %d (detents %d)", count, count / 4);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

// Fan power follows the encoder: each detent changes power by this many percent.
// Bump it up/down to make the knob coarser or finer.
#define FAN_PERCENT_PER_DETENT    1
#define ENCODER_COUNTS_PER_DETENT 4   // this encoder gives 4 counts per detent

// Control fan power with the encoder knob. Starts at 0; clamped to 0..100.
void test_fan_encoder(void) {
    encoder_handle_t enc;
    ESP_ERROR_CHECK(encoder_init(&(encoder_config_t){ .gpio_a = ENCODER_A_GPIO,
                                                      .gpio_b = ENCODER_B_GPIO }, &enc));
    fan_handle_t fan;
    ESP_ERROR_CHECK(fan_init(&(fan_config_t){ .pwm_gpio = FAN_PWM_GPIO }, &fan));

    int last_power = -1;
    while (1) {
        int count = 0;
        ESP_ERROR_CHECK(encoder_get_count(enc, &count));

        int detents = count / ENCODER_COUNTS_PER_DETENT;
        int power   = detents * FAN_PERCENT_PER_DETENT;
        if (power < 0)   power = 0;
        if (power > 100) power = 100;

        if (power != last_power) {           // only update/log on change
            fan_set_power(fan, (uint8_t)power);
            ESP_LOGI("fan+enc", "detents %d -> fan %d%%", detents, power);
            last_power = power;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
