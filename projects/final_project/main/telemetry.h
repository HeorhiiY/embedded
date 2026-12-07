#pragma once

#include <stdint.h>

// Machine-readable telemetry on the console UART (UART0), one CSV-ish line per
// control-loop sample:
//
//   H,t_ms,setpoint,dist_mm,vel,u,pwm,rpm,p,i,d <- once, from telemetry_init()
//   D,<t_ms>,<setpoint>,...,<rpm>,<p>,<i>,<d>   <- every telemetry_publish()
//
// tools/serial_logger.py turns these into runs/run_*.csv. Data goes ONLY through
// these lines; ESP_LOGx stays for human-readable messages.

typedef struct {
  uint32_t t_ms;      // esp_timer_get_time() / 1000, ms since boot
  uint16_t setpoint;  // target distance, mm
  uint16_t dist_mm;   // measured distance, mm
  float vel;          // d(dist_mm)/dt, mm/s
  float u;            // controller output before clamping, raw duty ticks (of FAN_DUTY_MAX)
  uint16_t pwm;       // fan duty actually applied, raw ticks (0..FAN_DUTY_MAX)
  int32_t rpm;        // fan speed; -1 = not measured (no tach yet)
  float p;            // P, I and D terms of u, raw duty ticks (u = bias + p + i + d);
  float i;            //   0 for loops without a PID
  float d;
} telem_t;

// Print the header line once. Call before the first telemetry_publish().
void telemetry_init(void);

// Emit one sample. Must be called from task context (one printf, which blocks
// on the stdout lock), never from an ISR or esp_timer callback.
//
// The interface is meant to stay as-is when this turns into a queue send to a
// separate telemetry task.
void telemetry_publish(const telem_t* s);
