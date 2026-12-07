#include "tests.h"

#include <inttypes.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "driver/gpio.h"
#include "VL53L1X_api.h"
#include "VL53L1X_calibration.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "config.h"
#include "telemetry.h"
#include "fan.h"
#include "encoder.h"

#define DEV 0x52   // ULD passes the 8-bit address; ignored by our platform layer

// Distance -> fan duty: closer hand blows harder.
// >= FAN_FAR_MM => off, <= FAN_NEAR_MM => full, linear in between. Tune to taste.
#define FAN_NEAR_MM 50
#define FAN_FAR_MM  400

static uint32_t distance_to_duty(uint16_t mm) {
    if (mm <= FAN_NEAR_MM) return FAN_DUTY_MAX;
    if (mm >= FAN_FAR_MM)  return 0;
    return FAN_DUTY_MAX * (FAN_FAR_MM - mm) / (FAN_FAR_MM - FAN_NEAR_MM);
}

#define TRANSISTOR_GPIO GPIO_NUM_16

static void tof_start_ranging(void);  // defined with the P-control test below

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

        uint32_t duty = distance_to_duty(mm);
        fan_set_duty(fan, duty);
        ESP_LOGI("tof", "%u mm (status %u) -> fan %" PRIu32, mm, status, duty);
    }
}

void test_transistor(void) {
    gpio_set_direction(TRANSISTOR_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(TRANSISTOR_GPIO, 1);
}

// Fan sweeps step by this many ticks (~1% of FAN_DUTY_MAX).
#define FAN_SWEEP_STEP 20

// Set a duty, log it, and hold for 10 s.
static void fan_hold(fan_handle_t fan, uint32_t duty) {
    fan_set_duty(fan, duty);
    ESP_LOGI("fan", "duty %" PRIu32, duty);
    vTaskDelay(pdMS_TO_TICKS(10000));
}

// Sweep the fan 1840..FAN_DUTY_MAX (~90..100%) and back, holding each step 10 s. Repeats.
void test_fan(void) {
    fan_handle_t fan;
    ESP_ERROR_CHECK(fan_init(&(fan_config_t){ .pwm_gpio = FAN_PWM_GPIO }, &fan));

    while (1) {
        for (int d = 1840; d <= FAN_DUTY_MAX; d += FAN_SWEEP_STEP) fan_hold(fan, d);  // up
        for (int d = FAN_DUTY_MAX - FAN_SWEEP_STEP; d > 1840; d -= FAN_SWEEP_STEP)
            fan_hold(fan, d);                                                         // and back
    }
}

// Hold the given fan duty for 5 s, printing the sensor distance every 0.5 s.
static void fan_step_with_distance(fan_handle_t fan, uint32_t duty) {
    fan_set_duty(fan, duty);
    for (int i = 0; i < 10; i++) {            // 10 x 0.5 s = 5 s
        uint8_t ready = 0, status;
        uint16_t mm;
        while (!ready) { VL53L1X_CheckForDataReady(DEV, &ready); vTaskDelay(1); }
        VL53L1X_GetRangeStatus(DEV, &status);
        VL53L1X_GetDistance(DEV, &mm);
        VL53L1X_ClearInterrupt(DEV);
        ESP_LOGI("fan+dist", "fan %" PRIu32 " | %u mm (status %u)", duty, mm, status);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

// Sweep the fan 1740..FAN_DUTY_MAX (~85..100%) and back, 5 s per step.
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
        for (int d = 1740; d <= FAN_DUTY_MAX; d += FAN_SWEEP_STEP) fan_step_with_distance(fan, d);
        for (int d = FAN_DUTY_MAX - FAN_SWEEP_STEP; d > 1740; d -= FAN_SWEEP_STEP)
            fan_step_with_distance(fan, d);                                   // and back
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

// Fan duty follows the encoder: each detent changes duty by this many ticks.
// Bump it up/down to make the knob coarser or finer (1 = finest, 20 ~ 1%).
#define FAN_DUTY_PER_DETENT       1
#define FAN_START_DUTY            ((int)(FAN_DUTY_MAX * 75 / 100))  // 1536 ticks = 75%, knob at 0
#define ENCODER_COUNTS_PER_DETENT 4   // this encoder gives 4 counts per detent

// Control fan duty with the encoder knob (open loop). Starts at FAN_START_DUTY; clamped to
// 0..FAN_DUTY_MAX. Runs at the ToF sensor's rate (~30 Hz) and publishes one
// telemetry sample per good reading, so the ball height for a given duty can be
// logged -- e.g. to find the hover duty for P_BASE_DUTY. No setpoint: sent as 0.
void test_fan_encoder(void) {
    encoder_handle_t enc;
    ESP_ERROR_CHECK(encoder_init(&(encoder_config_t){ .gpio_a = ENCODER_A_GPIO,
                                                      .gpio_b = ENCODER_B_GPIO }, &enc));
    fan_handle_t fan;
    ESP_ERROR_CHECK(fan_init(&(fan_config_t){ .pwm_gpio = FAN_PWM_GPIO }, &fan));

    tof_start_ranging();

    int last_duty = -1;

    // For the velocity estimate: previous good sample (dist, time).
    uint16_t prev_mm   = 0;
    int64_t  prev_t_us = -1;

    telemetry_init();

    while (1) {
        uint8_t ready = 0, status = 0;
        uint16_t mm = 0;
        while (!ready) { VL53L1X_CheckForDataReady(DEV, &ready); vTaskDelay(1); }
        VL53L1X_GetRangeStatus(DEV, &status);
        VL53L1X_GetDistance(DEV, &mm);
        VL53L1X_ClearInterrupt(DEV);
        int64_t t_us = esp_timer_get_time();   // sample time = when the reading came in

        int count = 0;
        ESP_ERROR_CHECK(encoder_get_count(enc, &count));

        int detents = count / ENCODER_COUNTS_PER_DETENT;
        int request = FAN_START_DUTY + detents * FAN_DUTY_PER_DETENT;  // before clamping
        int duty    = request;
        if (duty < 0)                 duty = 0;
        if (duty > (int)FAN_DUTY_MAX) duty = FAN_DUTY_MAX;

        if (duty != last_duty) {             // only update/log on change
            ESP_ERROR_CHECK(fan_set_duty(fan, (uint32_t)duty));
            ESP_LOGI("fan+enc", "detents %d -> fan %d", detents, duty);
            last_duty = duty;
        }

        // Bad reading (no ball in range etc.): the knob still works, just no sample.
        if (status != 0) continue;

        // Finite-difference velocity over consecutive good samples (0 on the first).
        float vel = 0.0f;
        if (prev_t_us >= 0 && t_us > prev_t_us) {
            vel = ((float)mm - (float)prev_mm) * 1e6f / (float)(t_us - prev_t_us);
        }
        prev_mm   = mm;
        prev_t_us = t_us;

        telemetry_publish(&(telem_t){
            .t_ms     = (uint32_t)(t_us / 1000),
            .setpoint = 0,   // open loop: no target
            .dist_mm  = mm,
            .vel      = vel,
            .u        = (float)request,
            .pwm      = (uint16_t)duty,
            .rpm      = -1,  // no tach input wired up yet
        });
    }
}

// ---------------------------------------------------------------------------
// P regulation: hold the ball at a fixed distance, Kp tuned live by the knob.
// ---------------------------------------------------------------------------

#define P_TARGET_MM 150  // setpoint

// Which way the sensor sees the ball: more fan duty lifts the ball higher.
//   1 = sensor ABOVE the ball looking down -> the gap SHRINKS as power rises
//   0 = sensor at the FAN looking up       -> the gap GROWS  as power rises
// Get this wrong and the loop runs away to a rail instead of settling; flip it
// if the fan slams to 100% (or to the floor) the moment the ball moves.
#define P_SENSOR_ABOVE_BALL 1

// The fan does nothing useful at low duty, so the P term rides on top of a bias:
// BASE is the open-loop guess at hover duty, and the output is clamped to the
// band where the fan actually spins. Tune BASE first with test_fan(), at Kp = 0.
// All in raw ticks of FAN_DUTY_MAX (2048).
#define P_BASE_DUTY 1556  // was 76%
#define P_MIN_DUTY  1249  // was 61%
#define P_MAX_DUTY  1864  // was 91%

// Knob -> Kp, in ticks of fan duty per mm of error. One detent = one step,
// so at 0.1 a 50 mm error asks for 5 more ticks per detent turned in.
// Starts at 0 (open loop, fan held at BASE): turn the knob up until it holds.
#define P_KP_PER_DETENT 0.1f   // ~0.005%/mm per detent (was 0.2)
#define P_KP_MAX        20.0f  // ~1%/mm, the old cap

// Bring up the I2C bus and the VL53L1X, ranging continuously at ~30 Hz.
static void tof_start_ranging(void) {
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

    uint8_t booted = 0;
    while (!booted) { VL53L1X_BootState(DEV, &booted); vTaskDelay(pdMS_TO_TICKS(2)); }
    VL53L1X_SensorInit(DEV);
    VL53L1X_SetDistanceMode(DEV, 1);          // 1 = short, 2 = long
    VL53L1X_SetTimingBudgetInMs(DEV, 33);
    VL53L1X_SetInterMeasurementInMs(DEV, 33);
    VL53L1X_StartRanging(DEV);
}

// Proportional control of ball height. The loop runs at the sensor's own rate
// (~30 Hz, one iteration per measurement), and the encoder sets Kp while it runs
// so the gain can be dialled in on the bench without reflashing.
//
// Pure P leaves a steady-state offset: the ball parks wherever BASE + Kp*err
// happens to balance gravity, not at the target, and raising Kp shrinks that
// offset until the loop starts oscillating. That is expected -- killing the
// offset needs an I term.
void test_distance_p_control(void) {
    encoder_handle_t enc;
    ESP_ERROR_CHECK(encoder_init(&(encoder_config_t){ .gpio_a = ENCODER_A_GPIO,
                                                      .gpio_b = ENCODER_B_GPIO }, &enc));
    fan_handle_t fan;
    ESP_ERROR_CHECK(fan_init(&(fan_config_t){ .pwm_gpio = FAN_PWM_GPIO }, &fan));

    tof_start_ranging();

    uint32_t duty = P_BASE_DUTY;      // held across bad readings
    int     last_detents = INT32_MIN; // forces one Kp log line on the first sample
    ESP_ERROR_CHECK(fan_set_duty(fan, duty));

    // For the velocity estimate: previous good sample (dist, time).
    uint16_t prev_mm   = 0;
    int64_t  prev_t_us = -1;

    telemetry_init();

    while (1) {
        uint8_t ready = 0, status = 0;
        uint16_t mm = 0;
        while (!ready) { VL53L1X_CheckForDataReady(DEV, &ready); vTaskDelay(1); }
        VL53L1X_GetRangeStatus(DEV, &status);
        VL53L1X_GetDistance(DEV, &mm);
        VL53L1X_ClearInterrupt(DEV);
        int64_t t_us = esp_timer_get_time();   // sample time = when the reading came in

        int   count   = 0;
        ESP_ERROR_CHECK(encoder_get_count(enc, &count));
        int   detents = count / ENCODER_COUNTS_PER_DETENT;
        float kp      = detents * P_KP_PER_DETENT;
        if (kp < 0.0f)      kp = 0.0f;          // knob below zero = open loop
        if (kp > P_KP_MAX)  kp = P_KP_MAX;

        if (status != 0) {
            // Out of range / too much ambient light / no target: don't steer on a
            // bogus number, just hold the last output and say so.
            ESP_LOGW("p-ctl", "range status %u, holding fan %" PRIu32, status, duty);
            continue;
        }

        // Positive error => ball is below target => needs more fan.
        float err = P_SENSOR_ABOVE_BALL ? (float)mm - P_TARGET_MM : P_TARGET_MM - (float)mm;
        float u   = P_BASE_DUTY + kp * err;      // raw controller output, logged unclamped
        float out = u;
        if (out < P_MIN_DUTY) out = P_MIN_DUTY;
        if (out > P_MAX_DUTY) out = P_MAX_DUTY;

        duty = (uint32_t)(out + 0.5f);
        ESP_ERROR_CHECK(fan_set_duty(fan, duty));

        // Finite-difference velocity over consecutive good samples (0 on the first).
        float vel = 0.0f;
        if (prev_t_us >= 0 && t_us > prev_t_us) {
            vel = ((float)mm - (float)prev_mm) * 1e6f / (float)(t_us - prev_t_us);
        }
        prev_mm   = mm;
        prev_t_us = t_us;

        telemetry_publish(&(telem_t){
            .t_ms     = (uint32_t)(t_us / 1000),
            .setpoint = P_TARGET_MM,
            .dist_mm  = mm,
            .vel      = vel,
            .u        = u,
            .pwm      = (uint16_t)duty,
            .rpm      = -1,   // no tach input wired up yet
        });

        // Human-readable: only when the knob actually moves, not every sample.
        if (detents != last_detents) {
            ESP_LOGI("p-ctl", "Kp %.2f ticks/mm (%d det)", kp, detents);
            last_detents = detents;
        }
    }
}

// ---------------------------------------------------------------------------
// PI regulation: same rig and setpoint as the P test, gains from Ziegler-Nichols.
// ---------------------------------------------------------------------------

// Ziegler-Nichols (closed loop) from the Kp = 0.8 P run: ultimate gain
// Ku = 0.8 ticks/mm, oscillation period Tu = 5 s (see README).
//   Kp = 0.45 * Ku      = 0.36   ticks/mm
//   Ti = Tu / 1.2       = 4.17   s
//   Ki = Kp / Ti        = 0.0864 ticks/(mm*s)
#define PI_KU   0.8f
#define PI_TU_S 5.0f
#define PI_KP   (0.45f * PI_KU)
#define PI_KI   (PI_KP / (PI_TU_S / 1.2f))

// dt is capped so the first good sample after a run of bad readings can't add
// a big step to the integral (~3 samples at 30 Hz).
#define PI_DT_MAX_S 0.1f

// The integral is stored already multiplied by Ki, in ticks, and clamped to the
// width of the output band: it never needs to move the output further than that.
#define PI_I_LIMIT ((float)(P_MAX_DUTY - P_MIN_DUTY))

// PI control of ball height. Fixed gains (no knob); otherwise the same loop as
// test_distance_p_control(): ~30 Hz, one iteration per measurement, output
// clamped to P_MIN_DUTY..P_MAX_DUTY around the P_BASE_DUTY bias.
//
// The I term removes the steady-state offset of pure P: it keeps growing while
// any error remains, so in effect it learns the exact hover duty, and BASE is
// only the starting guess.
//
// Anti-windup: while the output sits on a clamp and the error would push it
// further into that clamp, the integral is frozen. Otherwise, e.g. with the
// ball lying on the bottom at start-up, it would keep growing and the ball would
// overshoot badly once it finally moves.
void test_distance_pi_control(void) {
    fan_handle_t fan;
    ESP_ERROR_CHECK(fan_init(&(fan_config_t){ .pwm_gpio = FAN_PWM_GPIO }, &fan));

    tof_start_ranging();

    uint32_t duty  = P_BASE_DUTY;  // held across bad readings
    float    integ = 0.0f;         // I term, ticks (already x Ki)
    ESP_ERROR_CHECK(fan_set_duty(fan, duty));

    // Previous good sample (dist, time): for dt and the velocity estimate.
    uint16_t prev_mm   = 0;
    int64_t  prev_t_us = -1;

    ESP_LOGI("pi-ctl", "Kp %.3f ticks/mm, Ki %.4f ticks/(mm*s) (ZN: Ku %.2f, Tu %.1f s)",
             PI_KP, PI_KI, PI_KU, PI_TU_S);
    telemetry_init();

    while (1) {
        uint8_t ready = 0, status = 0;
        uint16_t mm = 0;
        while (!ready) { VL53L1X_CheckForDataReady(DEV, &ready); vTaskDelay(1); }
        VL53L1X_GetRangeStatus(DEV, &status);
        VL53L1X_GetDistance(DEV, &mm);
        VL53L1X_ClearInterrupt(DEV);
        int64_t t_us = esp_timer_get_time();   // sample time = when the reading came in

        if (status != 0) {
            // Don't steer (or integrate) on a bogus number: hold the last output.
            ESP_LOGW("pi-ctl", "range status %u, holding fan %" PRIu32, status, duty);
            continue;
        }

        // Time since the previous good sample, 0 on the first one.
        float dt = 0.0f;
        if (prev_t_us >= 0 && t_us > prev_t_us) dt = (float)(t_us - prev_t_us) * 1e-6f;
        if (dt > PI_DT_MAX_S) dt = PI_DT_MAX_S;

        // Positive error => ball is below target => needs more fan.
        float err = P_SENSOR_ABOVE_BALL ? (float)mm - P_TARGET_MM : P_TARGET_MM - (float)mm;
        float p   = PI_KP * err;

        // Anti-windup (conditional integration): skip the update if the output is
        // already on a clamp and this error would only push it further in.
        float u_try   = P_BASE_DUTY + p + integ;
        bool  push_hi = u_try >= P_MAX_DUTY && err > 0.0f;
        bool  push_lo = u_try <= P_MIN_DUTY && err < 0.0f;
        if (!push_hi && !push_lo) {
            integ += PI_KI * err * dt;
            if (integ >  PI_I_LIMIT) integ =  PI_I_LIMIT;
            if (integ < -PI_I_LIMIT) integ = -PI_I_LIMIT;
        }

        float u   = P_BASE_DUTY + p + integ;     // raw controller output, logged unclamped
        float out = u;
        if (out < P_MIN_DUTY) out = P_MIN_DUTY;
        if (out > P_MAX_DUTY) out = P_MAX_DUTY;

        duty = (uint32_t)(out + 0.5f);
        ESP_ERROR_CHECK(fan_set_duty(fan, duty));

        // Finite-difference velocity over consecutive good samples (0 on the first).
        float vel = dt > 0.0f ? ((float)mm - (float)prev_mm) / dt : 0.0f;
        prev_mm   = mm;
        prev_t_us = t_us;

        telemetry_publish(&(telem_t){
            .t_ms     = (uint32_t)(t_us / 1000),
            .setpoint = P_TARGET_MM,
            .dist_mm  = mm,
            .vel      = vel,
            .u        = u,
            .pwm      = (uint16_t)duty,
            .rpm      = -1,     // no tach input wired up yet
            .i        = integ,
        });
    }
}
