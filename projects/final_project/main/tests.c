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
#include "pid.h"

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
// No honeycomb:
// #define P_BASE_DUTY 1556  // was 76%
// #define P_MIN_DUTY  1249  // was 61%
// #define P_MAX_DUTY  1864  // was 91%

// With honeycomb: base +-15% of FAN_DUTY_MAX (+-307 ticks).
#define P_BASE_DUTY 1634  // ~80%
#define P_MIN_DUTY  1327  // ~65%
#define P_MAX_DUTY  1941  // ~95%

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

// Block until the next ranging result, then read it. t_us = when it came in.
static void tof_wait_sample(uint16_t *mm, uint8_t *status, int64_t *t_us) {
    uint8_t ready = 0;
    while (!ready) { VL53L1X_CheckForDataReady(DEV, &ready); vTaskDelay(1); }
    VL53L1X_GetRangeStatus(DEV, status);
    VL53L1X_GetDistance(DEV, mm);
    VL53L1X_ClearInterrupt(DEV);
    *t_us = esp_timer_get_time();
}

// Fan wind-up before any closed loop starts: hold the nominal (bias) duty for
// this long so the fan reaches speed and the ball lifts off the floor, instead
// of the controller seeing a dead plant and winding its I term / relay against it.
#define WINDUP_MS 10000

// Set the fan to the bias duty (P_BASE_DUTY) and wait WINDUP_MS.
static void fan_windup(fan_handle_t fan, const char *tag) {
    ESP_ERROR_CHECK(fan_set_duty(fan, P_BASE_DUTY));
    ESP_LOGI(tag, "wind-up: fan %d for %d ms", P_BASE_DUTY, WINDUP_MS);
    vTaskDelay(pdMS_TO_TICKS(WINDUP_MS));
    ESP_LOGI(tag, "wind-up done, control on");
}

// PID config for this rig: setpoint 150 mm, bias/clamps above, sensor direction.
// dt_max caps the I step after a run of bad readings (~3 samples at 30 Hz).
static pid_config_t ball_pid_config(pid_gains_t gains) {
    return (pid_config_t){
        .gains   = gains,
        .out_min = P_MIN_DUTY,
        .out_max = P_MAX_DUTY,
        .bias    = P_BASE_DUTY,
        .reverse = P_SENSOR_ABOVE_BALL,  // gap shrinks as the fan lifts the ball
        .dt_max  = 0.1f,
    };
}

// Run the ball-height loop forever with the given controller: one iteration per
// sensor sample (~30 Hz), duty and telemetry every good sample. Bad readings
// (range status != 0) hold the last duty and skip the controller entirely.
// on_sample, if set, runs before each update (e.g. to read a knob into the gains).
static void ball_loop(pid_ctrl_t *pid, fan_handle_t fan, const char *tag,
                      void (*on_sample)(pid_ctrl_t *pid, void *arg), void *arg) {
    uint32_t duty      = P_BASE_DUTY;  // held across bad readings
    int64_t  prev_t_us = -1;           // previous good sample, for dt
    fan_windup(fan, tag);              // leaves the fan at duty = P_BASE_DUTY

    telemetry_init();

    while (1) {
        uint16_t mm = 0;
        uint8_t  status = 0;
        int64_t  t_us = 0;
        tof_wait_sample(&mm, &status, &t_us);

        if (on_sample) on_sample(pid, arg);

        if (status != 0) {
            // Out of range / too much ambient light / no target: don't steer on a
            // bogus number, just hold the last output and say so.
            ESP_LOGW(tag, "range status %u, holding fan %" PRIu32, status, duty);
            continue;
        }

        float dt = prev_t_us >= 0 ? (float)(t_us - prev_t_us) * 1e-6f : 0.0f;  // 0 on the first
        prev_t_us = t_us;

        duty = (uint32_t)(pid_update(pid, P_TARGET_MM, mm, dt) + 0.5f);
        ESP_ERROR_CHECK(fan_set_duty(fan, duty));

        const pid_terms_t *t = pid_last(pid);
        telemetry_publish(&(telem_t){
            .t_ms     = (uint32_t)(t_us / 1000),
            .setpoint = P_TARGET_MM,
            .dist_mm  = mm,
            .vel      = t->rate,
            .u        = t->u,
            .pwm      = (uint16_t)duty,
            .rpm      = -1,   // no tach input wired up yet
            .p        = t->p,
            .i        = t->i,
            .d        = t->d,
        });
    }
}

// Knob state for the on_sample callbacks: the encoder and the last detent count
// seen, so a callback only acts (and logs) when the knob actually moves.
typedef struct {
    encoder_handle_t enc;
    int              last_detents;
} knob_t;

// Knob position in detents; false if it hasn't moved since the last call.
static bool knob_moved(knob_t *k, int *detents) {
    int count = 0;
    ESP_ERROR_CHECK(encoder_get_count(k->enc, &count));
    *detents = count / ENCODER_COUNTS_PER_DETENT;
    if (*detents == k->last_detents) return false;
    k->last_detents = *detents;
    return true;
}

static void knob_init(knob_t *k) {
    k->last_detents = INT32_MIN;   // forces one log line on the first sample
    ESP_ERROR_CHECK(encoder_init(&(encoder_config_t){ .gpio_a = ENCODER_A_GPIO,
                                                      .gpio_b = ENCODER_B_GPIO }, &k->enc));
}

// Knob -> Kp for the P test.
static void p_knob_to_kp(pid_ctrl_t *pid, void *arg) {
    int detents;
    if (!knob_moved(arg, &detents)) return;

    float kp = detents * P_KP_PER_DETENT;
    if (kp < 0.0f)     kp = 0.0f;          // knob below zero = open loop
    if (kp > P_KP_MAX) kp = P_KP_MAX;
    pid_set_gains(pid, (pid_gains_t){ .kp = kp });
    ESP_LOGI("p-ctl", "Kp %.2f ticks/mm (%d det)", kp, detents);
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
    knob_t knob;
    knob_init(&knob);
    fan_handle_t fan;
    ESP_ERROR_CHECK(fan_init(&(fan_config_t){ .pwm_gpio = FAN_PWM_GPIO }, &fan));

    tof_start_ranging();

    pid_config_t cfg = ball_pid_config((pid_gains_t){ 0 });  // Kp from the knob, no I/D
    pid_ctrl_t   pid;
    pid_init(&pid, &cfg);

    ball_loop(&pid, fan, "p-ctl", p_knob_to_kp, &knob);
}

// ---------------------------------------------------------------------------
// PI and PID regulation: same rig and setpoint as the P test, gains from
// Ziegler-Nichols.
// ---------------------------------------------------------------------------

// Measured on this rig with the P test (see README): ultimate gain Ku and the
// period Tu of the steady oscillation at that gain.
#define BALL_KU   0.8f  // ticks/mm
#define BALL_TU_S 5.0f  // s

// PI test: Kp = 0.45 Ku = 0.36 ticks/mm, Ti = Tu / 1.2 = 4.17 s,
// Ki = Kp / Ti = 0.0864 ticks/(mm*s). To try another rule, change PI_RULE
// (PID_ZN_PID, PID_TL_PI, PID_TL_PID, ...).
#define PI_RULE PID_ZN_PI

// PI control of ball height with fixed gains (no knob); otherwise the same loop
// as test_distance_p_control(). The I term removes the steady-state offset of
// pure P: in effect it learns the exact hover duty, and BASE is only the
// starting guess. Anti-windup, the dt cap etc. live in components/pid.
void test_distance_pi_control(void) {
    fan_handle_t fan;
    ESP_ERROR_CHECK(fan_init(&(fan_config_t){ .pwm_gpio = FAN_PWM_GPIO }, &fan));

    tof_start_ranging();

    pid_gains_t g = pid_gains_from_ku_tu(BALL_KU, BALL_TU_S, PI_RULE);
    pid_config_t cfg = ball_pid_config(g);
    pid_ctrl_t   pid;
    pid_init(&pid, &cfg);

    ESP_LOGI("pi-ctl", "Kp %.3f, Ki %.4f, Kd %.3f (from Ku %.2f, Tu %.1f s)",
             g.kp, g.ki, g.kd, BALL_KU, BALL_TU_S);
    ball_loop(&pid, fan, "pi-ctl", NULL, NULL);
}

// PID test: gains from BALL_KU / BALL_TU_S with the rule passed in. With
// PID_ZN_PID: Kp = 0.6 Ku = 0.48 ticks/mm, Ti = Tu / 2 = 2.5 s, Td = Tu / 8 =
// 0.625 s, so Ki = 0.192 ticks/(mm*s) and Kd = 0.30 ticks*s/mm.
//
// Knob -> d_filter_tau, the low-pass on the D term, in s. Starts at 0 (no
// filter): turn it up until the d column stops jumping from sample to sample.
// Rule of thumb Td / 10 ~ 0.06 s (2 samples at 30 Hz); too much delays D and
// costs its damping.
#define PID_TAU_PER_DETENT 0.01f  // s per detent
#define PID_TAU_MAX        0.5f   // s

static void pid_knob_to_tau(pid_ctrl_t *pid, void *arg) {
    int detents;
    if (!knob_moved(arg, &detents)) return;

    float tau = detents * PID_TAU_PER_DETENT;
    if (tau < 0.0f)        tau = 0.0f;     // knob below zero = no filter
    if (tau > PID_TAU_MAX) tau = PID_TAU_MAX;
    pid_set_d_filter_tau(pid, tau);
    ESP_LOGI("pid-ctl", "D filter tau %.2f s (%d det)", tau, detents);
}

// Full PID control of ball height: fixed gains from the given tuning rule
// (PID_ZN_PID, PID_TL_PID, ...), the knob sets the D filter while it runs.
// Otherwise the same loop as the P and PI tests. With a rule that has no D term
// (PID_ZN_PI, PID_TL_PI, PID_ZN_P) the knob does nothing useful.
void test_distance_pid_control(pid_rule_t rule) {
    knob_t knob;
    knob_init(&knob);
    fan_handle_t fan;
    ESP_ERROR_CHECK(fan_init(&(fan_config_t){ .pwm_gpio = FAN_PWM_GPIO }, &fan));

    tof_start_ranging();

    pid_gains_t g = pid_gains_from_ku_tu(BALL_KU, BALL_TU_S, rule);
    pid_config_t cfg = ball_pid_config(g);   // d_filter_tau = 0 until the knob moves
    pid_ctrl_t   pid;
    pid_init(&pid, &cfg);

    ESP_LOGI("pid-ctl", "Kp %.3f, Ki %.4f, Kd %.3f (from Ku %.2f, Tu %.1f s)",
             g.kp, g.ki, g.kd, BALL_KU, BALL_TU_S);
    ball_loop(&pid, fan, "pid-ctl", pid_knob_to_tau, &knob);
}

// ---------------------------------------------------------------------------
// Relay autotuning (Astrom-Hagglund): no PID, the fan is switched like an
// on/off relay around the hover duty and the ball settles into a limit cycle.
// For now this only drives the relay and streams telemetry; Pu, a, Ku and the
// Tyreus-Luyben gains get worked out from the logged run.
// ---------------------------------------------------------------------------

// Relay output = RELAY_U0 +/- RELAY_D. U0 should be as close to the true hover
// duty as possible, otherwise the cycle is lopsided (longer on one side) and
// the Ku estimate gets worse. Expected amplitude a ~ 4 d / (pi Ku): with the
// old Ku ~ 0.8 ticks/mm and d = 40 that is ~65 mm; scale d to taste.
#define RELAY_U0     P_BASE_DUTY  // ticks
#define RELAY_D      80           // ticks, 10=~0.5% of FAN_DUTY_MAX
#define RELAY_EPS_MM 5            // hysteresis band +/- around the setpoint, mm

// Relay control of ball height. Same rig and setpoint as the P/PI/PID tests,
// one iteration per sensor sample (~30 Hz). Ball below the setpoint by more
// than eps -> U0 + d; above it by more than eps -> U0 - d; inside the band the
// relay keeps its last state. Bad readings hold the last duty. Starts with a
// WINDUP_MS hold at the bias duty (fan_windup).
//
// Telemetry: u = pwm = relay output, p = +/-d (the relay state), i = d = 0.
void test_relay_autotune(void) {
    fan_handle_t fan;
    ESP_ERROR_CHECK(fan_init(&(fan_config_t){ .pwm_gpio = FAN_PWM_GPIO }, &fan));

    tof_start_ranging();

    int      relay     = +1;               // start pushing up until the first good sample
    uint32_t duty      = P_BASE_DUTY;      // what fan_windup() leaves on
    uint16_t prev_mm   = 0;
    int64_t  prev_t_us = -1;
    fan_windup(fan, "relay");

    ESP_LOGI("relay", "u0 %d, d %d ticks, eps %d mm, setpoint %d mm",
             RELAY_U0, RELAY_D, RELAY_EPS_MM, P_TARGET_MM);
    telemetry_init();

    while (1) {
        uint16_t mm = 0;
        uint8_t  status = 0;
        int64_t  t_us = 0;
        tof_wait_sample(&mm, &status, &t_us);

        if (status != 0) {
            ESP_LOGW("relay", "range status %u, holding fan %" PRIu32, status, duty);
            continue;
        }

        // How far the ball is BELOW the setpoint, mm (negative = above it).
        int below = P_SENSOR_ABOVE_BALL ? (int)mm - P_TARGET_MM : P_TARGET_MM - (int)mm;
        if (below > RELAY_EPS_MM)  relay = +1;
        if (below < -RELAY_EPS_MM) relay = -1;

        duty = (uint32_t)(RELAY_U0 + relay * RELAY_D);
        ESP_ERROR_CHECK(fan_set_duty(fan, duty));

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
            .u        = (float)duty,
            .pwm      = (uint16_t)duty,
            .rpm      = -1,   // no tach input wired up yet
            .p        = (float)(relay * RELAY_D),
        });
    }
}
