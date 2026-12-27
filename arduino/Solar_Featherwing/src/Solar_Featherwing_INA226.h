/*!
 * @file Solar_Featherwing_INA226.h
 *
 * Small driver for the INA226 on the solar input.
 *
 * It takes one measurement when asked and is shut down the rest of the time:
 * about 330 uA while measuring, 0.5 uA in shutdown (typical, TI data sheet).
 *
 * MIT license, all text here must be included in any redistribution.
 */
#ifndef SOLAR_FEATHERWING_INA226_H
#define SOLAR_FEATHERWING_INA226_H

#include "Arduino.h"
#include <Adafruit_BusIO_Register.h>
#include <Adafruit_I2CDevice.h>

/*!
 *  @brief  One-shot INA226 current and voltage monitor
 */
class Solar_Featherwing_INA226 {
public:
  /// Find the chip. False = not there
  bool begin(uint8_t i2c_addr, TwoWire *theWire, float shunt_ohms);
  /// Start one measurement, about 9 ms
  void startMeasurement(void);
  /// Wait until it is ready. False = took too long
  bool waitForMeasurement(uint16_t timeout_ms = 50);
  /// Panel voltage in volts
  float readBusVoltage(void);
  /// Panel current in mA
  float readCurrent_mA(void);
  /// Measure all the time
  void startContinuous(void);
  /// Shut down, 0.5 uA
  void shutdown(void);

private:
  /// Read a register
  uint16_t _read(uint8_t reg);
  /// Write a register
  void _write(uint8_t reg, uint16_t value);

  Adafruit_I2CDevice *_i2c_dev = NULL;
  float _shunt_ohms = 0.015;
};

#endif // SOLAR_FEATHERWING_INA226_H
