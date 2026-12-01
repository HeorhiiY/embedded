#pragma once

#include "driver/i2c_master.h"


#define I2C_PORT I2C_NUM_0
#define I2C_SDA_GPIO GPIO_NUM_10
#define I2C_SCL_GPIO GPIO_NUM_9
// #define I2C_HZ 100000
// #define I2C_TIMEOUT_MS 200

#define FAN_PWM_GPIO GPIO_NUM_16  // fan PWM, via inverting transistor

#define ENCODER_A_GPIO GPIO_NUM_6  // rotary encoder channel A
#define ENCODER_B_GPIO GPIO_NUM_5  // rotary encoder channel B

