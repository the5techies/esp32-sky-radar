#include "TCA9554PWR.h"

/*****************************************************  Operation register REG   ****************************************************/   
uint8_t I2C_Read_EXIO(uint8_t REG) {
  Wire.beginTransmission(TCA9554_ADDRESS);                
  Wire.write(REG);                                        
  uint8_t result = Wire.endTransmission();               
  if (result != 0) {                                     
    printf("The I2C transmission fails. - I2C Read EXIO\r\n");
  }
  Wire.requestFrom(TCA9554_ADDRESS, 1); 
  uint8_t bitsStatus;
  if (Wire.available()) {                  
    bitsStatus = Wire.read(); 
  }                       
  return bitsStatus;                                     
}

uint8_t I2C_Write_EXIO(uint8_t REG, uint8_t Data) {
  Wire.beginTransmission(TCA9554_ADDRESS);                
  Wire.write(REG);                                        
  Wire.write(Data);                                       
  uint8_t result = Wire.endTransmission();                  
  if (result != 0) {    
    printf("The I2C transmission fails. - I2C Write EXIO\r\n");
    return -1;
  }
  return 0;                                             
}

/********************************************************** Set EXIO mode **********************************************************/
void Mode_EXIO(uint8_t Pin, uint8_t State) {
  uint8_t bitsStatus = I2C_Read_EXIO(TCA9554_CONFIG_REG);
  uint8_t Data;
  
  if(State == 1) {
    // Input mode - SET the bit
    Data = (0x01 << (Pin-1)) | bitsStatus;
  } else {
    // Output mode - CLEAR the bit
    Data = (~(0x01 << (Pin-1))) & bitsStatus;
  }
  
  uint8_t result = I2C_Write_EXIO(TCA9554_CONFIG_REG, Data);
  if (result != 0) {
    printf("I/O Configuration Failure !!!\r\n");
  }
}

void Mode_EXIOS(uint8_t PinState) {
  uint8_t result = I2C_Write_EXIO(TCA9554_CONFIG_REG, PinState);  
  if (result != 0) {   
    printf("I/O Configuration Failure !!!\r\n");
  }
}

/********************************************************** Read EXIO status **********************************************************/
uint8_t Read_EXIO(uint8_t Pin) {
  uint8_t inputBits = I2C_Read_EXIO(TCA9554_INPUT_REG);          
  uint8_t bitStatus = (inputBits >> (Pin-1)) & 0x01; 
  return bitStatus;                                  
}

uint8_t Read_EXIOS(uint8_t REG = TCA9554_INPUT_REG) {
  uint8_t inputBits = I2C_Read_EXIO(REG);                     
  return inputBits;     
}

/********************************************************** Set the EXIO output status **********************************************************/
void Set_EXIO(uint8_t Pin, uint8_t State) {
  uint8_t Data;
  if(State < 2 && Pin < 9 && Pin > 0) {  
    uint8_t bitsStatus = Read_EXIOS(TCA9554_OUTPUT_REG);
    if(State == 1)                                     
      Data = (0x01 << (Pin-1)) | bitsStatus; 
    else if(State == 0)                  
      Data = (~(0x01 << (Pin-1))) & bitsStatus;      
    uint8_t result = I2C_Write_EXIO(TCA9554_OUTPUT_REG, Data);  
    if (result != 0) {                         
      printf("Failed to set GPIO!!!\r\n");
    }
  }
  else {                                         
    printf("Parameter error, please enter the correct parameter!\r\n");
  }
}

void Set_EXIOS(uint8_t PinState) {
  uint8_t result = I2C_Write_EXIO(TCA9554_OUTPUT_REG, PinState); 
  if (result != 0) {                  
    printf("Failed to set GPIO!!!\r\n");
  }
}

/********************************************************** Flip EXIO state **********************************************************/
void Set_Toggle(uint8_t Pin) {
  uint8_t bitsStatus = Read_EXIO(Pin);                 
  Set_EXIO(Pin, (bool)!bitsStatus); 
}

/********************************************************* TCA9554PWR Initializes the device ***********************************************************/
void TCA9554PWR_Init(uint8_t PinState) {
  Mode_EXIOS(PinState);
  
  // Auto-initialize buzzer on EXIO_PIN8
  Mode_EXIO(EXIO_PIN8, 0);     // Set as output mode (now this will work!)
  Set_EXIO(EXIO_PIN8, Low);    // Ensure buzzer starts OFF
}

/********************************************************** Buzzer Control (EXIO_PIN8) **********************************************************/
void Buzzer_On() {
    Set_EXIO(EXIO_PIN8, High);
}

void Buzzer_Off() {
    Set_EXIO(EXIO_PIN8, Low);
}

void Buzzer_Beep(uint16_t duration_ms) {
    Buzzer_On();
    delay(duration_ms);
    Buzzer_Off();
}