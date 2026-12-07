#pragma once

#include "pid.h"  // pid_rule_t

// Bench test routines. Each is self-contained: it initialises the peripherals
// it needs and then loops forever. Call one from app_main().

void test_distance_sensor(void);   // ToF distance -> fan power, logs mm
void test_transistor(void);        // drive the fan transistor GPIO high (fan off)
void test_fan(void);               // sweep fan power up and back
void test_fan_and_distance(void);  // sweep fan power + print distance every 0.5 s
void test_encoder(void);           // print rotary encoder count
void test_fan_encoder(void);       // fan duty follows the encoder knob, + ToF telemetry
void test_distance_p_control(void);  // P control of ball height, Kp from the encoder
void test_distance_pi_control(void); // PI control of ball height, fixed Ziegler-Nichols gains
void test_distance_pid_control(pid_rule_t rule);  // PID, gains from rule, D filter tau from the knob
void test_relay_autotune(void);       // relay (bang-bang +/-d around hover) limit cycle, for Ku/Pu
