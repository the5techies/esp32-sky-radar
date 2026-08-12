#include "I2C_Driver.h"

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

static SemaphoreHandle_t i2c_mutex = NULL;

void I2C_Init(void) {
  // Created before any task that uses the bus. Driver_Init() calls
  // I2C_Init() before spawning sensor_task, and the LVGL thread only
  // reads touch after LCD_Init(), so there is no window where a caller
  // can find a NULL mutex - but I2C_Lock() tolerates it anyway.
  if (i2c_mutex == NULL) i2c_mutex = xSemaphoreCreateMutex();

  Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
}

void I2C_Lock(void) {
  if (i2c_mutex) xSemaphoreTake(i2c_mutex, portMAX_DELAY);
}

void I2C_Unlock(void) {
  if (i2c_mutex) xSemaphoreGive(i2c_mutex);
}

// 寄存器地址为 8 位的
// NOTE: returns 0 on SUCCESS - see the header before changing this.
bool I2C_Read(uint8_t Driver_addr, uint8_t Reg_addr, uint8_t *Reg_data, uint32_t Length)
{
  I2C_Lock();

  Wire.beginTransmission(Driver_addr);
  Wire.write(Reg_addr);
  if ( Wire.endTransmission(true)){
    I2C_Unlock();
    printf("The I2C transmission fails. - I2C Read\r\n");
    return -1;
  }

  // Check how many bytes actually arrived. Wire.read() returns -1 when the
  // FIFO is empty, which would silently fill the caller's buffer with 0xFF
  // and look like real data.
  uint32_t got = Wire.requestFrom(Driver_addr, Length);
  if (got != Length) {
    I2C_Unlock();
    printf("The I2C transmission fails. - I2C Read short (%u/%u)\r\n",
           (unsigned)got, (unsigned)Length);
    return -1;
  }
  for (uint32_t i = 0; i < Length; i++) {
    *Reg_data++ = Wire.read();
  }

  I2C_Unlock();
  return 0;
}

bool I2C_Write(uint8_t Driver_addr, uint8_t Reg_addr, const uint8_t *Reg_data, uint32_t Length)
{
  I2C_Lock();

  Wire.beginTransmission(Driver_addr);
  Wire.write(Reg_addr);
  for (uint32_t i = 0; i < Length; i++) {
    Wire.write(*Reg_data++);
  }
  if ( Wire.endTransmission(true))
  {
    I2C_Unlock();
    printf("The I2C transmission fails. - I2C Write\r\n");
    return -1;
  }

  I2C_Unlock();
  return 0;
}
