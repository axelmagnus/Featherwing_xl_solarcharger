/*!
 * @file Solar_Featherwing_INA226.cpp
 *
 * Small one-shot driver for the INA226 on the solar input.
 *
 * MIT license, all text here must be included in any redistribution.
 */
#include "Solar_Featherwing_INA226.h"

#define INA226_REG_CONFIG 0x00  ///< Averaging, conversion time and mode
#define INA226_REG_VSHUNT 0x01  ///< Shunt voltage, signed, 2.5 uV per bit
#define INA226_REG_VBUS 0x02    ///< Bus voltage, 1.25 mV per bit
#define INA226_REG_MASK 0x06    ///< Bit 3 is "conversion ready"
#define INA226_REG_MFG_ID 0xFE  ///< Reads 0x5449, "TI" in ASCII
#define INA226_MFG_ID 0x5449    ///< Texas Instruments

// Average 4 samples, 1.1 ms each for current and voltage: about 9 ms in all.
// The last digit is the mode: 3 = measure once, 7 = all the time, 0 = shutdown.
#define INA226_CONFIG_ONESHOT 0x4323
#define INA226_CONFIG_CONTINUOUS 0x4327
#define INA226_CONFIG_SHUTDOWN 0x4320

/**************************************************************************/
/*!
    @brief  Finds the chip, checks that it really is an INA226, and shuts it
            down until it is needed. Called by Solar_Featherwing::begin(). Must
            come before all the other functions here.
    @param  i2c_addr 0x41 on the Solar Featherwing
    @param  theWire The I2C bus
    @param  shunt_ohms Value of the shunt resistor, 0.015 on the Wing
    @return True if the chip answered with the right ID
*/
/**************************************************************************/
bool Solar_Featherwing_INA226::begin(uint8_t i2c_addr, TwoWire *theWire,
                                     float shunt_ohms) {
  _shunt_ohms = shunt_ohms;
  // First time here? Make the connection.
  if (!_i2c_dev) {
    _i2c_dev = new Adafruit_I2CDevice(i2c_addr, theWire);
  }
  // No answer at the address, or not the ID of an INA226?
  if (!_i2c_dev->begin() || _read(INA226_REG_MFG_ID) != INA226_MFG_ID) {
    return false;
  }
  shutdown();
  return true;
}

/**************************************************************************/
/*!
    @brief  Starts one measurement of voltage and current, and returns at once.
            It takes about 9 ms, so you can do something else before
            waitForMeasurement(). Writing the mode also wakes the chip from
            shutdown.
    @return Nothing
*/
/**************************************************************************/
void Solar_Featherwing_INA226::startMeasurement(void) {
  _write(INA226_REG_CONFIG, INA226_CONFIG_ONESHOT);
}

/**************************************************************************/
/*!
    @brief  Waits until the measurement is ready. Call it after
            startMeasurement(), and before you read the results.
    @param  timeout_ms Give up after this long. Normally left out (50 ms)
    @return True if a fresh result is ready, false if it took too long
*/
/**************************************************************************/
bool Solar_Featherwing_INA226::waitForMeasurement(uint16_t timeout_ms) {
  uint32_t start = millis();
  // Ask again and again while the "ready" bit is not set
  while (!(_read(INA226_REG_MASK) & 0x0008)) {
    // Has it taken too long?
    if (millis() - start > timeout_ms) {
      return false;
    }
    delay(1);
  }
  return true;
}

/**************************************************************************/
/*!
    @brief  Gives the panel voltage from the latest measurement. Does not start
            a new one.
    @return Volts
*/
/**************************************************************************/
float Solar_Featherwing_INA226::readBusVoltage(void) {
  return _read(INA226_REG_VBUS) * 0.00125;
}

/**************************************************************************/
/*!
    @brief  Gives the current from the panel in the latest measurement. Does not
            start a new one. Worked out from the shunt voltage (current =
            voltage / resistance), so the chip's calibration register is not
            needed.
    @return Milliamps, positive = the panel delivers
*/
/**************************************************************************/
float Solar_Featherwing_INA226::readCurrent_mA(void) {
  int16_t raw = (int16_t)_read(INA226_REG_VSHUNT);
  return raw * 0.0025 / _shunt_ohms; // 2.5 uV = 0.0025 mV per bit
}

/**************************************************************************/
/*!
    @brief  Lets the chip measure all the time, until the next
            startMeasurement() or shutdown(). Used by deepSleep() when you
            choose to leave the solar monitor on.
    @return Nothing
*/
/**************************************************************************/
void Solar_Featherwing_INA226::startContinuous(void) {
  _write(INA226_REG_CONFIG, INA226_CONFIG_CONTINUOUS);
}

/**************************************************************************/
/*!
    @brief  Shuts the chip down, from about 330 uA to 0.5 uA. The last results
            can still be read. Called after every measurement.
    @return Nothing
*/
/**************************************************************************/
void Solar_Featherwing_INA226::shutdown(void) {
  _write(INA226_REG_CONFIG, INA226_CONFIG_SHUTDOWN);
}

/**************************************************************************/
/*!
    @brief  Reads one 16-bit register from the chip. Internal, used by the
            functions above.
    @param  reg Register address, INA226_REG_...
    @return The content of the register
*/
/**************************************************************************/
uint16_t Solar_Featherwing_INA226::_read(uint8_t reg) {
  Adafruit_BusIO_Register r(_i2c_dev, reg, 2, MSBFIRST);
  return (uint16_t)r.read();
}

/**************************************************************************/
/*!
    @brief  Writes one 16-bit register in the chip. Internal, used by the
            functions above.
    @param  reg Register address, INA226_REG_...
    @param  value What to write
    @return Nothing
*/
/**************************************************************************/
void Solar_Featherwing_INA226::_write(uint8_t reg, uint16_t value) {
  Adafruit_BusIO_Register r(_i2c_dev, reg, 2, MSBFIRST);
  r.write(value, 2);
}
