#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Discrete PID controller. Plain C, no hardware or RTOS dependencies: the caller
 * measures time and passes dt to every update.
 *
 *   u   = bias + P + I + D
 *   P   = Kp * err
 *   I   = sum(Ki * err * dt)          stored already multiplied by Ki
 *   D   = -Kd * d(measurement)/dt     on the measurement, optionally low-pass filtered
 *   out = clamp(u, out_min, out_max)
 *
 *   err = setpoint - measurement      (reverse = false)
 *   err = measurement - setpoint      (reverse = true)
 *
 * Units are whatever the caller uses: Kp in out/meas, Ki in out/(meas*s), Kd in
 * out*s/meas, dt in seconds.
 *
 * Usage: the caller owns the struct (static, global or on the stack; no heap),
 * and the pointer to it is the handle:
 *
 *   pid_ctrl_t pid;
 *   pid_init(&pid, &(pid_config_t){
 *       .gains   = pid_gains_from_ku_tu(0.8f, 5.0f, PID_ZN_PI),
 *       .out_min = 1249, .out_max = 1864, .bias = 1556,
 *       .reverse = true, .dt_max = 0.1f,
 *   });
 *   ...
 *   float out = pid_update(&pid, setpoint, measurement, dt);
 *
 * The struct's fields are declared below only so the caller can allocate it:
 * never read or write them directly, use the functions.
 *
 * Not thread-safe: one task owns a controller. Changing gains from another task
 * needs a mutex (or a queue to the owning task).
 */

/** Controller gains. */
typedef struct {
    float kp; /**< proportional, out per unit of error */
    float ki; /**< integral, out per (unit of error * s) */
    float kd; /**< derivative, out * s per unit of measurement */
} pid_gains_t;

/** Everything that configures a controller. Zero-initialised fields are off. */
typedef struct {
    pid_gains_t gains;
    float out_min;      /**< output clamp, low */
    float out_max;      /**< output clamp, high; must be > out_min */
    float bias;         /**< feed-forward added to the output (e.g. hover duty) */
    bool  reverse;      /**< true: err = measurement - setpoint */
    float dt_max;       /**< cap on dt for the I term, s, e.g. after missed samples; 0 = no cap */
    float d_filter_tau; /**< time constant of the low-pass on the D term, s; 0 = no filter */
} pid_config_t;

/** What the last pid_update() computed, e.g. for telemetry. */
typedef struct {
    float err;       /**< error, with the reverse sign applied */
    float p, i, d;   /**< the three terms (i = integral state after this update) */
    float u;         /**< bias + p + i + d, before clamping */
    float out;       /**< u clamped to out_min..out_max: the returned value */
    float rate;      /**< d(measurement)/dt, raw (unfiltered); 0 on the first update */
    bool  saturated; /**< out != u */
} pid_terms_t;

/** Controller state. Allocate it, but use only the functions below on it. */
typedef struct {
    pid_config_t cfg;
    float        integ;     /* I term, already x Ki */
    float        rate_filt; /* low-passed d(measurement)/dt */
    float        prev_meas;
    bool         has_prev;
    pid_terms_t  last;
} pid_ctrl_t;

/** Tuning rules for pid_gains_from_ku_tu(). */
typedef enum {
    PID_ZN_P,   /**< Ziegler-Nichols P:   Kp = 0.5 Ku */
    PID_ZN_PI,  /**< Ziegler-Nichols PI:  Kp = 0.45 Ku, Ti = Tu / 1.2 */
    PID_ZN_PID, /**< Ziegler-Nichols PID: Kp = 0.6 Ku,  Ti = Tu / 2,   Td = Tu / 8 */
    PID_TL_PI,  /**< Tyreus-Luyben PI:    Kp = Ku / 3.2, Ti = 2.2 Tu */
    PID_TL_PID, /**< Tyreus-Luyben PID:   Kp = Ku / 2.2, Ti = 2.2 Tu, Td = Tu / 6.3 */
} pid_rule_t;

/** Initialise (or re-initialise) a controller: copies cfg, clears all state. */
void pid_init(pid_ctrl_t *pid, const pid_config_t *cfg);

/**
 * Run one step and return the clamped output.
 *
 * @param dt  Seconds since the previous update. Pass 0 on the first one: the
 *            I and D terms then don't change. For the I term dt is capped at
 *            cfg.dt_max; D uses the real dt.
 *
 * Anti-windup: while the output is on a clamp and the error would push it
 * further in, the integral is frozen. It is also limited to
 * +-(out_max - out_min).
 */
float pid_update(pid_ctrl_t *pid, float setpoint, float measurement, float dt);

/** Clear the integral and the derivative memory; config and gains are kept. */
void pid_reset(pid_ctrl_t *pid);

/**
 * Change the gains while running. Bumpless for Ki: the integral is stored as
 * Ki * sum(err * dt), so a new Ki only changes how fast it grows from now on.
 * A new Kp or Kd takes effect immediately, so the output steps with it.
 */
void pid_set_gains(pid_ctrl_t *pid, pid_gains_t gains);

/** Change the output clamp; the integral is re-limited to the new band. */
void pid_set_limits(pid_ctrl_t *pid, float out_min, float out_max);

/** Change the feed-forward bias. */
void pid_set_bias(pid_ctrl_t *pid, float bias);

/**
 * Change the time constant of the D-term low-pass, s; 0 = no filter. The
 * filter state is kept, so the D term doesn't jump when tau changes.
 */
void pid_set_d_filter_tau(pid_ctrl_t *pid, float tau);

/** Current gains. */
pid_gains_t pid_get_gains(const pid_ctrl_t *pid);

/** Terms of the last pid_update() (all 0 before the first). */
const pid_terms_t *pid_last(const pid_ctrl_t *pid);

/** Gains from a measured ultimate gain Ku and oscillation period Tu (s). */
pid_gains_t pid_gains_from_ku_tu(float ku, float tu, pid_rule_t rule);

#ifdef __cplusplus
}
#endif
