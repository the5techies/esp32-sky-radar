#pragma once
#include <Wire.h>

#define I2C_SCL_PIN       7
#define I2C_SDA_PIN       15

void I2C_Init(void);

/*  RETURN CONVENTION: 0 = SUCCESS, non-zero = failure.
 *
 *  Yes, that is inverted from what `bool` suggests, and the failure path
 *  literally does `return -1`. It is load-bearing: RTC_PCF85063.cpp
 *  assigns the result to an esp_err_t and tests `if (ret != ESP_OK)`.
 *  Do NOT "fix" this to true-means-success without updating that file.
 */
bool I2C_Read(uint8_t Driver_addr, uint8_t Reg_addr, uint8_t *Reg_data, uint32_t Length);
bool I2C_Write(uint8_t Driver_addr, uint8_t Reg_addr, const uint8_t *Reg_data, uint32_t Length);

/*  Bus serialisation.
 *
 *  The I2C bus is shared between sensor_task (core 0: IMU, RTC, battery at
 *  10 Hz) and the LVGL thread (core 1: CST820 touch, every indev poll).
 *  Without a lock those transfers interleave and corrupt each other, which
 *  showed up as failed touch reads - and a failed touch read used to be
 *  turned into a phantom press at garbage coordinates.
 *
 *  I2C_Read/I2C_Write take this internally. Call it directly only when
 *  driving Wire by hand (see Touch_CST820.cpp).
 */
void I2C_Lock(void);
void I2C_Unlock(void);
