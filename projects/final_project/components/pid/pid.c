#include "pid.h"

#include <string.h>

static float clampf(float x, float lo, float hi)
{
    if (x < lo) return lo;
    if (x > hi) return hi;
    return x;
}

/* The integral never needs to move the output further than the band is wide. */
static float i_limit(const pid_config_t *cfg)
{
    float w = cfg->out_max - cfg->out_min;
    return w > 0.0f ? w : 0.0f;
}

void pid_init(pid_ctrl_t *pid, const pid_config_t *cfg)
{
    memset(pid, 0, sizeof(*pid));
    pid->cfg = *cfg;
}

void pid_reset(pid_ctrl_t *pid)
{
    pid->integ     = 0.0f;
    pid->rate_filt = 0.0f;
    pid->prev_meas = 0.0f;
    pid->has_prev  = false;
}

float pid_update(pid_ctrl_t *pid, float setpoint, float measurement, float dt)
{
    const pid_config_t *cfg  = &pid->cfg;
    const float         sign = cfg->reverse ? -1.0f : 1.0f;

    if (dt < 0.0f) dt = 0.0f;
    float dt_i = (cfg->dt_max > 0.0f && dt > cfg->dt_max) ? cfg->dt_max : dt;

    float err = sign * (setpoint - measurement);
    float p   = cfg->gains.kp * err;

    /* D on the measurement, not the error: a setpoint step gives no kick.
     * Rate uses the real dt, so after a gap it is the true average rate. */
    float rate = 0.0f;
    if (pid->has_prev && dt > 0.0f) {
        rate = (measurement - pid->prev_meas) / dt;
        if (cfg->d_filter_tau > 0.0f) {
            float alpha = dt / (cfg->d_filter_tau + dt);
            pid->rate_filt += alpha * (rate - pid->rate_filt);
        } else {
            pid->rate_filt = rate;
        }
    }
    pid->prev_meas = measurement;
    pid->has_prev  = true;
    float d = -sign * cfg->gains.kd * pid->rate_filt;

    /* Anti-windup (conditional integration): skip the update while the output
     * is on a clamp and this error would only push it further in. */
    float u_try   = cfg->bias + p + pid->integ + d;
    bool  push_hi = u_try >= cfg->out_max && err > 0.0f;
    bool  push_lo = u_try <= cfg->out_min && err < 0.0f;
    if (!push_hi && !push_lo) {
        float lim  = i_limit(cfg);
        pid->integ = clampf(pid->integ + cfg->gains.ki * err * dt_i, -lim, lim);
    }

    float u   = cfg->bias + p + pid->integ + d;
    float out = clampf(u, cfg->out_min, cfg->out_max);

    pid->last = (pid_terms_t){
        .err       = err,
        .p         = p,
        .i         = pid->integ,
        .d         = d,
        .u         = u,
        .out       = out,
        .rate      = rate,
        .saturated = out != u,
    };
    return out;
}

void pid_set_gains(pid_ctrl_t *pid, pid_gains_t gains)
{
    pid->cfg.gains = gains;
}

void pid_set_limits(pid_ctrl_t *pid, float out_min, float out_max)
{
    pid->cfg.out_min = out_min;
    pid->cfg.out_max = out_max;
    float lim        = i_limit(&pid->cfg);
    pid->integ       = clampf(pid->integ, -lim, lim);
}

void pid_set_bias(pid_ctrl_t *pid, float bias)
{
    pid->cfg.bias = bias;
}

void pid_set_d_filter_tau(pid_ctrl_t *pid, float tau)
{
    pid->cfg.d_filter_tau = tau > 0.0f ? tau : 0.0f;
}

pid_gains_t pid_get_gains(const pid_ctrl_t *pid)
{
    return pid->cfg.gains;
}

const pid_terms_t *pid_last(const pid_ctrl_t *pid)
{
    return &pid->last;
}

pid_gains_t pid_gains_from_ku_tu(float ku, float tu, pid_rule_t rule)
{
    float kp = 0.0f, ti = 0.0f, td = 0.0f; /* ti = 0 => no I term */
    switch (rule) {
    case PID_ZN_P:   kp = 0.5f * ku;                                      break;
    case PID_ZN_PI:  kp = 0.45f * ku; ti = tu / 1.2f;                     break;
    case PID_ZN_PID: kp = 0.6f * ku;  ti = tu / 2.0f;  td = tu / 8.0f;    break;
    case PID_TL_PI:  kp = ku / 3.2f;  ti = 2.2f * tu;                     break;
    case PID_TL_PID: kp = ku / 2.2f;  ti = 2.2f * tu;  td = tu / 6.3f;    break;
    }
    return (pid_gains_t){
        .kp = kp,
        .ki = ti > 0.0f ? kp / ti : 0.0f,
        .kd = kp * td,
    };
}
