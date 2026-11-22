/**
  *
  * Copyright (c) 2023 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */

#include "vl53l1_platform.h"
#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
	
#define TIMEOUT_MS 100
static i2c_master_dev_handle_t s_dev;

void vl53l1_platform_init(i2c_master_dev_handle_t dev) { s_dev = dev; }

int8_t VL53L1_WriteMulti(uint16_t dev, uint16_t reg, uint8_t *data, uint32_t n) {
    uint8_t buf[2 + 64];
    if (n > 64) return -1;
    buf[0] = reg >> 8; buf[1] = reg & 0xFF;
    memcpy(&buf[2], data, n);
    return i2c_master_transmit(s_dev, buf, n + 2, TIMEOUT_MS) == ESP_OK ? 0 : -1;
}

int8_t VL53L1_ReadMulti(uint16_t dev, uint16_t reg, uint8_t *data, uint32_t n) {
    uint8_t a[2] = { reg >> 8, reg & 0xFF };
    return i2c_master_transmit_receive(s_dev, a, 2, data, n, TIMEOUT_MS) == ESP_OK ? 0 : -1;
}

int8_t VL53L1_WrByte(uint16_t dev, uint16_t reg, uint8_t v)  { return VL53L1_WriteMulti(dev, reg, &v, 1); }
int8_t VL53L1_WrWord(uint16_t dev, uint16_t reg, uint16_t v) {
    uint8_t b[2] = { v >> 8, v & 0xFF };
    return VL53L1_WriteMulti(dev, reg, b, 2);
}
int8_t VL53L1_WrDWord(uint16_t dev, uint16_t reg, uint32_t v) {
    uint8_t b[4] = { v >> 24, v >> 16, v >> 8, v };
    return VL53L1_WriteMulti(dev, reg, b, 4);
}

int8_t VL53L1_RdByte(uint16_t dev, uint16_t reg, uint8_t *v) { return VL53L1_ReadMulti(dev, reg, v, 1); }
int8_t VL53L1_RdWord(uint16_t dev, uint16_t reg, uint16_t *v) {
    uint8_t b[2]; int8_t s = VL53L1_ReadMulti(dev, reg, b, 2);
    *v = (b[0] << 8) | b[1]; return s;
}
int8_t VL53L1_RdDWord(uint16_t dev, uint16_t reg, uint32_t *v) {
    uint8_t b[4]; int8_t s = VL53L1_ReadMulti(dev, reg, b, 4);
    *v = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | (b[2] << 8) | b[3]; return s;
}

int8_t VL53L1_WaitMs(uint16_t dev, int32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms) ? pdMS_TO_TICKS(ms) : 1); return 0; }
