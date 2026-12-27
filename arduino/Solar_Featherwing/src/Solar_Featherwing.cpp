/*!
 * @file Solar_Featherwing.cpp
 *
 * Arduino library for the Solar Featherwing.
 *
 * How the state of charge works
 * -----------------------------
 * The INA228 adds up all the current in and out of the battery (coulomb
 * counting), also while the Feather sleeps. Charge left is then:
 *
 *     charge at the starting point + what has been counted since
 *
 * The starting point has to be stored where it survives deep sleep, resets and
 * new sketches. The M0 has no good place for that, so we keep it inside the
 * INA228 itself: its alert limit registers hold any number, and the Wing does
 * not use the ALERT pin. They are cleared only if the battery is unplugged, and
 * then the old value is worthless anyway.
 *
 *   BUVL                    a marker, plus "is the value exact?" in bit 0
 *   PWR_LIMIT, TEMP_LIMIT   the starting point in uAh, high and low half
 *
 * This is why ina228.begin() must be called with skipReset = true. A normal
 * begin() clears the chip, and the count with it.
 *
 * MIT license, all text here must be included in any redistribution.
 */
#include "Solar_Featherwing.h"

#include <Adafruit_LC709203F.h>
// Does this Feather have a NeoPixel? Without one, that library is not needed.
#if SOLARWING_HAS_NEOPIXEL
#include <Adafruit_NeoPixel.h>
#endif

// Deep sleep works differently on the two chip families, so each has its own
// library: ESP32 first, then M0 and M4 (SAMD).
#if defined(ARDUINO_ARCH_ESP32)
#include "driver/gpio.h"
#include "esp_sleep.h"
#elif defined(ARDUINO_ARCH_SAMD)
#include <Adafruit_SleepyDog.h>
#endif

/***************************** INA228 set-up ********************************/

// 15 mOhm shunt. With the +-40.96 mV range that is 2.73 A full scale.
#define SHUNT_OHMS 0.015
#define SHUNT_MAX_AMPS 2.73

#define INA228_CONFIG_RANGE 0x0010  // +-40.96 mV range
#define INA228_CONFIG_RSTACC 0x4000 // clear the charge counter

// Measure all the time: current 4120 us, voltage and temperature 540 us each,
// average of 4. Current gets most of the time, so the counter misses little.
#define INA228_ADC_RUN 0xF9E1
#define INA228_ADC_SHUTDOWN 0x09E1 // the same with mode = 0

#define INA228_MARKER 0x2280 // "this chip holds our starting point"

/************************** MAX17048 gauge chip *****************************/

#define GAUGE_MAX17048 0x36
#define GAUGE_LC709203F 0x0B
#define MAX17048_REG_VCELL 0x02 // 78.125 uV per bit
#define MAX17048_REG_HIBRT 0x0A // 0x0000 = never hibernate, 0xFFFF = always

/************************ Battery voltage and charge ************************/

// Typical resting voltage of a LiPo cell. Only used for the first guess, before
// the battery has been full once.
static const struct {
  float volts;
  uint8_t percent;
} lipo_curve[] = {{4.20, 100}, {4.15, 95}, {4.11, 90}, {4.08, 85}, {4.02, 80},
                  {3.98, 75},  {3.95, 70}, {3.91, 65}, {3.87, 60}, {3.85, 55},
                  {3.84, 50},  {3.82, 45}, {3.80, 40}, {3.79, 35}, {3.77, 30},
                  {3.75, 25},  {3.73, 20}, {3.71, 15}, {3.69, 10}, {3.61, 5},
                  {3.27, 0}};
#define LIPO_POINTS (sizeof(lipo_curve) / sizeof(lipo_curve[0]))

// Default NeoPixel colours, highest voltage first
static const solarwing_color_t default_colors[] = {
    {4.10, 0x0000FF, "blue"},   {3.90, 0x00FF60, "teal"},
    {3.70, 0x00FF00, "green"},  {3.55, 0xFFB000, "yellow"},
    {3.40, 0xFF4000, "orange"}, {0.00, 0xFF0000, "red"}};

// The NeoPixel, on boards that have one
#if SOLARWING_HAS_NEOPIXEL
static Adafruit_NeoPixel pixel(1, PIN_NEOPIXEL, NEO_GRB + NEO_KHZ800);
#endif
// The older gauge chip, found on some ESP32-S2 and S3 Feathers
#if defined(SOLARWING_LOAD_GAUGE)
static Adafruit_LC709203F lc709203f;
#endif

// Only the plain ESP32-S2 Feather, which exists in two versions
#if defined(ARDUINO_ADAFRUIT_FEATHER_ESP32S2)
// Which level turns the I2C power on? See _powerI2C(). -1 = not needed
static RTC_DATA_ATTR int8_t i2c_on_level = -1;
#endif

/**************************************************************************/
/*!
    @brief  Sets everything up: turns the booster and the NeoPixel off, turns
            the I2C power on, and starts the two monitors and the Feather's own
            gauge chip.

            Call it once in setup(), after you have changed any `settings`. On
            the ESP32 boards setup() runs again after every deep sleep, and that
            is fine: a running charge count is left alone.
    @param  theWire The I2C bus, normally left out (= Wire)
    @return True if the battery monitor was found. False usually means that no
            battery is connected, because the INA228 is powered from it. A
            missing solar monitor does not give false, see foundINA226()
*/
/**************************************************************************/
bool Solar_Featherwing::begin(TwoWire *theWire) {
  _wire = theWire;

  boosterOff();
  _powerI2C(true);
// Only the plain ESP32-S2 Feather needs this
#if defined(ARDUINO_ADAFRUIT_FEATHER_ESP32S2)
  // Did deepSleep() store a level, because the I2C power was kept on?
  if (i2c_on_level >= 0) { // kept on during the sleep, see _powerI2C()
    digitalWrite(SOLARWING_I2C_POWER_PIN, i2c_on_level);
    i2c_on_level = -1;
  }
#endif

// Is this a board with a display?
#if defined(TFT_BACKLITE)
  // TFT boards: the backlight takes far more than the rest of the Feather
  pinMode(TFT_BACKLITE, OUTPUT);
  digitalWrite(TFT_BACKLITE, LOW);
#endif

// Only the ESP32 boards can lock a pin during sleep
#if defined(ARDUINO_ARCH_ESP32)
  // If the last deepSleep() kept some power pins on, they are still locked.
  // Their normal state is set above, so let go of the locks now.
  gpio_hold_dis((gpio_num_t)SOLARWING_BOOSTER_PIN);
// Does this board have a power pin for I2C?
#if defined(SOLARWING_I2C_POWER_PIN)
  gpio_hold_dis((gpio_num_t)SOLARWING_I2C_POWER_PIN);
#endif
// Does this board have a power pin for the NeoPixel?
#if defined(NEOPIXEL_POWER)
  gpio_hold_dis((gpio_num_t)NEOPIXEL_POWER);
#endif
  gpio_deep_sleep_hold_dis();
#endif

  setPixel(0);

  _wire->begin();

  // Third argument: skipReset = true, or the charge count is lost
  _found228 = ina228.begin(SOLARWING_INA228_ADDR, _wire, true);
  // Did the battery monitor answer?
  if (_found228) {
    // First time here? Make our own connection to the chip, for the registers
    // that the Adafruit library does not use.
    if (!_dev228) {
      _dev228 = new Adafruit_I2CDevice(SOLARWING_INA228_ADDR, _wire);
    }
    _dev228->begin();
    _startINA228();
  }
  _found226 = _ina226.begin(SOLARWING_INA226_ADDR, _wire, SHUNT_OHMS);
  _gaugeBegin();

  return _found228;
}

/**************************************************************************/
/*!
    @brief  Measures everything, and works out the charge and where the power
            comes from. The results are in `reading`, for example
            wing.reading.battery_V.

            Call it each time you want fresh values, and before boosterOn(),
            showStatus() and sourcePresent(), which all look at the latest
            reading. Takes up to about 45 ms. It also corrects the charge count
            when the battery is full or empty.
    @return True if there are new values. False if the battery monitor was not
            found by begin(), and then `reading` is unchanged
*/
/**************************************************************************/
bool Solar_Featherwing::read(void) {
  // Was the battery monitor never found? Then there is nothing to read.
  if (!_found228) {
    return false;
  }

  // Is there a solar monitor?
  if (_found226) {
    _ina226.startMeasurement(); // measures while we wait for the INA228
  }
  _waitINA228();

  reading.battery_V = ina228.getBusVoltage_V();
  reading.battery_mA = ina228.getCurrent_mA();
  reading.board_C = ina228.readDieTemp();

  reading.solar_V = 0;
  reading.solar_mA = 0;
  // Is there a solar monitor? If not, the solar values stay 0.
  if (_found226) {
    // Did it finish in time?
    if (_ina226.waitForMeasurement()) {
      reading.solar_V = _ina226.readBusVoltage();
      reading.solar_mA = _ina226.readCurrent_mA();
    }
    _ina226.shutdown();
  }

  reading.load_V = _readLoad();
  reading.source = findSource(reading, settings);

  _correctCharge();
  reading.charge_mAh = getCharge_mAh();
  reading.percent =
      constrain(100.0 * reading.charge_mAh / settings.battery_mAh, 0.0, 100.0);
  reading.percent_exact = _read228(INA2XX_REG_BUVL) & 1;
  return true;
}

/***************************** State of charge ******************************/

/**************************************************************************/
/*!
    @brief  Tells how much charge is left in the battery: the starting point
            plus what the INA228 has counted since then. Asks the chip each
            time, so there is no need to call read() first, except once with a
            new battery.

            read() puts the same value in reading.charge_mAh. Use this one when
            you want the charge without a whole measurement, such as just before
            and after a sleep.
    @return mAh. 0 if there is no battery monitor, or before the first read()
            with a new battery. Can go a little outside 0 to battery_mAh before
            read() corrects it
*/
/**************************************************************************/
float Solar_Featherwing::getCharge_mAh(void) {
  // No battery monitor, or no starting point yet?
  if (!_found228 || _need_guess) {
    return 0;
  }
  int32_t start_uAh = (int32_t)(((uint32_t)_read228(INA2XX_REG_PWRLIMIT) << 16) |
                                _read228(INA2XX_REG_TEMPLIMIT));
  return start_uAh / 1000.0 + ina228.readCharge() / 3.6; // 1 mAh = 3.6 coulomb
}

/**************************************************************************/
/*!
    @brief  Tells the library how much charge the battery holds right now.
            Clears the INA228's counter, and stores the value in the chip as the
            new starting point.

            The library does this by itself when the battery is full or empty.
            Call it yourself if you know better, for example with the full
            capacity for a battery that you have just charged somewhere else.
    @param  mAh The charge
    @param  exact True (normal) if you are sure. False if it is a guess, and
            then reading.percent_exact is false too
    @return Nothing
*/
/**************************************************************************/
void Solar_Featherwing::setCharge_mAh(float mAh, bool exact) {
  // No battery monitor? Then there is nowhere to store it.
  if (!_found228) {
    return;
  }
  uint32_t uAh = (uint32_t)(int32_t)(mAh * 1000.0);

  // Counter to zero, then store the new starting point
  _write228(INA2XX_REG_CONFIG, INA228_CONFIG_RANGE | INA228_CONFIG_RSTACC);
  _write228(INA2XX_REG_CONFIG, INA228_CONFIG_RANGE);
  _write228(INA2XX_REG_PWRLIMIT, uAh >> 16);
  _write228(INA2XX_REG_TEMPLIMIT, uAh & 0xFFFF);
  _write228(INA2XX_REG_BUVL, INA228_MARKER | (exact ? 1 : 0));
  _need_guess = false;
}

/**************************************************************************/
/*!
    @brief  Keeps the charge count right. Counting drifts a little over time, so
            it is corrected when the battery is known to be full or empty. For a
            new battery it also makes the first guess, from the voltage.

            Internal. Called by read() after every measurement, with the new
            values in `reading`.
    @return Nothing
*/
/**************************************************************************/
void Solar_Featherwing::_correctCharge(void) {
  float volts = reading.battery_V;
  float mA = reading.battery_mA;

  // Is there no starting point, because the battery is new to us?
  if (_need_guess) {
    // Take away what the current adds or removes, then look up the voltage
    float rest = volts - mA / 1000.0 * settings.battery_ohms;
    float percent = 0;
    // Higher than the top of the table?
    if (rest >= lipo_curve[0].volts) {
      percent = 100;
    } else {
      // Go down the table to the first line that is not above our voltage
      for (uint8_t i = 1; i < LIPO_POINTS; i++) {
        // Is this the line? Then the answer is between it and the line before.
        if (rest >= lipo_curve[i].volts) {
          float part = (rest - lipo_curve[i].volts) /
                       (lipo_curve[i - 1].volts - lipo_curve[i].volts);
          percent = lipo_curve[i].percent +
                    part * (lipo_curve[i - 1].percent - lipo_curve[i].percent);
          break;
        }
      }
    }
    setCharge_mAh(settings.battery_mAh * percent / 100.0, false);
  }

  // Full: high voltage, and the charger has (almost) stopped
  if (sourcePresent() && volts >= settings.full_volts &&
      mA > -settings.current_mA && mA < settings.full_max_mA) {
    setCharge_mAh(settings.battery_mAh);
  }
  // Empty: low voltage without a heavy load to blame it on
  else if (reading.source == SOLARWING_SOURCE_BATTERY &&
           volts <= settings.empty_volts && mA > -settings.empty_max_mA) {
    setCharge_mAh(0);
  }
  // Counted past the ends: stop there, but it is no more exact than before
  else {
    bool exact = _read228(INA2XX_REG_BUVL) & 1;
    float charge = getCharge_mAh();
    // More than a full battery?
    if (charge > settings.battery_mAh) {
      setCharge_mAh(settings.battery_mAh, exact);
    } else if (charge < 0) {
      // Less than an empty one?
      setCharge_mAh(0, exact);
    }
  }
}

/***************************** Power source *********************************/

/**************************************************************************/
/*!
    @brief  Works out where the power comes from.

            LOAD (seen by the Feather's battery monitor) is about 4.4 V when
            solar or USB carries the load, and at or just below the battery
            voltage when the battery does. A full battery comes close to 4.4 V,
            and the analog pins are not that exact, so the battery current has
            the last word: an awake Feather always uses more than 5 mA. If that
            does not come from the battery, there must be a source.

            Can't be seen: a USB source too weak for the load. The battery then
            helps, and it looks just like running on the battery.

            Called by read(), which puts the answer in reading.source. It uses
            nothing but its two parameters, so it can also be tested with
            made-up numbers.
    @param  r The readings to look at
    @param  s The limits to use
    @return The source, one of the SOLARWING_SOURCE_... values
*/
/**************************************************************************/
solarwing_source_t
Solar_Featherwing::findSource(const solarwing_reading_t &r,
                              const solarwing_settings_t &s) {
  bool discharging = r.battery_mA < -s.current_mA;
  bool solar = r.solar_mA > s.current_mA;
  bool load_high = r.load_V > 0 && r.load_V > r.battery_V + s.load_margin_V;

  // Is LOAD clearly above the battery, or is the battery not being used? Then
  // something else runs the board: solar if the panel gives current, otherwise
  // USB.
  if (load_high || !discharging) {
    return solar ? SOLARWING_SOURCE_SOLAR : SOLARWING_SOURCE_USB;
  }
  // From here on the battery is being used
  return solar ? SOLARWING_SOURCE_SHARED : SOLARWING_SOURCE_BATTERY;
}

/**************************************************************************/
/*!
    @brief  Tells if solar or USB carries the whole load, so that the battery is
            not being drained. Useful before something that takes a lot of
            power. Looks at the latest read(), so call that first.
    @return True if so. False on battery, when solar and battery share the load,
            and before the first read()
*/
/**************************************************************************/
bool Solar_Featherwing::sourcePresent(void) {
  return reading.source == SOLARWING_SOURCE_SOLAR ||
         reading.source == SOLARWING_SOURCE_USB;
}

/**************************************************************************/
/*!
    @brief  Gives the power source from the latest read() as text, for printing
            or for sending to Adafruit IO.
    @return The name, such as "battery" or "solar". "unknown" before the first
            read()
*/
/**************************************************************************/
const __FlashStringHelper *Solar_Featherwing::sourceName(void) {
  switch (reading.source) {
  case SOLARWING_SOURCE_BATTERY:
    return F("battery");
  case SOLARWING_SOURCE_SOLAR:
    return F("solar");
  case SOLARWING_SOURCE_USB:
    return F("USB");
  case SOLARWING_SOURCE_SHARED:
    return F("solar + battery");
  default:
    return F("unknown");
  }
}

/**************************************************************************/
/*!
    @brief  Measures the LOAD voltage with the Feather's own battery monitor. It
            sits on the Feather's BAT pin, which the Wing feeds from LOAD.
            Depending on the board that is an analog pin or a gauge chip.

            Internal. Called by read(), which puts the value in reading.load_V.
    @return Volts, or 0 if there is no monitor
*/
/**************************************************************************/
float Solar_Featherwing::_readLoad(void) {
// Is it an analog pin on this board?
#if defined(SOLARWING_LOAD_PIN)
  // Two equal resistors halve the voltage. Average some readings.
  uint32_t sum = 0;
// ESP32 V2 and HUZZAH32, or M0 and M4?
#if defined(ARDUINO_ARCH_ESP32)
  for (uint8_t i = 0; i < 8; i++) {
    sum += analogReadMilliVolts(SOLARWING_LOAD_PIN); // factory calibrated
  }
  return sum / 8.0 * 2.0 / 1000.0;
#else
  // M0 and M4 measure against the 3.3 V supply. If the battery is so low that
  // the regulator can't hold 3.3 V, this reads too high.
  analogReadResolution(12);
  analogRead(SOLARWING_LOAD_PIN); // the first one after a pin change is off
  for (uint8_t i = 0; i < 8; i++) {
    sum += analogRead(SOLARWING_LOAD_PIN);
  }
  analogReadResolution(10); // back to the Arduino default
  return sum / 8.0 * 2.0 * 3.3 / 4096.0;
#endif
#else
  // Is it the newer gauge chip?
  if (_gauge == GAUGE_MAX17048) {
    Adafruit_BusIO_Register vcell(_devGauge, MAX17048_REG_VCELL, 2, MSBFIRST);
    return vcell.read() * 78.125 / 1000000.0;
  }
// Only boards that may have the older chip include its library
#if defined(SOLARWING_LOAD_GAUGE)
  // Is it the older gauge chip?
  if (_gauge == GAUGE_LC709203F) {
    return lc709203f.cellVoltage();
  }
#endif
  return 0;
#endif
}

/**************************************************************************/
/*!
    @brief  Finds out which gauge chip the Feather has, and wakes it up. Only
            ESP32-S2 and S3 Feathers have one: on other boards this does
            nothing.

            Internal. Called by begin(). Takes 0.3 seconds extra if the chip was
            asleep.
    @return Nothing. The I2C address is stored in _gauge, 0 = none found
*/
/**************************************************************************/
void Solar_Featherwing::_gaugeBegin(void) {
// Is this a board with a gauge chip?
#if defined(SOLARWING_LOAD_GAUGE)
  // First time here? Make the connection.
  if (!_devGauge) {
    _devGauge = new Adafruit_I2CDevice(GAUGE_MAX17048, _wire);
  }
  // Does the newer chip answer?
  if (_devGauge->begin()) {
    _gauge = GAUGE_MAX17048;
    // The Adafruit_MAX1704X library resets this chip in begin(). We only want
    // the voltage, quickly, so read it directly. While hibernating it measures
    // just once in 45 s: turn that off and wait for a fresh value.
    Adafruit_BusIO_Register hibrt(_devGauge, MAX17048_REG_HIBRT, 2, MSBFIRST);
    // Is hibernation allowed? Turn it off.
    if (hibrt.read() != 0) {
      hibrt.write((uint32_t)0, 2);
      delay(300);
    }
  } else if (lc709203f.begin(_wire)) {
    // Or is it the older chip?
    _gauge = GAUGE_LC709203F;
  }
#endif
}

/**************************************************************************/
/*!
    @brief  Puts the Feather's gauge chip to sleep, which saves about 20 uA.
            Does nothing on boards without one.

            Internal. Called by deepSleep() if you ask for SOLARWING_OFF_GAUGE.
            begin() wakes it up again on the ESP32 boards.
    @return Nothing
*/
/**************************************************************************/
void Solar_Featherwing::_gaugeSleep(void) {
// Is this a board with a gauge chip?
#if defined(SOLARWING_LOAD_GAUGE)
  // The newer chip: let it hibernate all the time
  if (_gauge == GAUGE_MAX17048) {
    Adafruit_BusIO_Register hibrt(_devGauge, MAX17048_REG_HIBRT, 2, MSBFIRST);
    hibrt.write((uint32_t)0xFFFF, 2);
  } else if (_gauge == GAUGE_LC709203F) {
    // The older chip has a sleep mode
    lc709203f.setPowerMode(LC709203F_POWER_SLEEP);
  }
#endif
}

/******************************** INA228 ************************************/

/**************************************************************************/
/*!
    @brief  Starts the INA228, or carries on if it is already counting for us.
            It looks in the chip for our marker and settings. If they are there,
            the charge count is kept. If not, the battery is new or another
            sketch has used the chip, and the next read() makes a new guess.

            Internal. Called by begin(), and by deepSleep() after the sleep on
            M0 and M4.
    @return Nothing. _need_guess is set to true if the count is lost
*/
/**************************************************************************/
void Solar_Featherwing::_startINA228(void) {
  bool ours = (_read228(INA2XX_REG_BUVL) & ~1) == INA228_MARKER;
  bool same_range = _read228(INA2XX_REG_CONFIG) == INA228_CONFIG_RANGE;
  uint16_t old_cal = _read228(INA2XX_REG_SHUNTCAL);

  // Is the chip set to another range? Then set ours.
  if (!same_range) {
    _write228(INA2XX_REG_CONFIG, INA228_CONFIG_RANGE);
  }
  // The library needs this every time, to know the scale of the results
  ina228.setShunt(SHUNT_OHMS, SHUNT_MAX_AMPS);
  bool same_cal = _read228(INA2XX_REG_SHUNTCAL) == old_cal;

  // Is it not measuring the way we want, or shut down? Start it.
  if (_read228(INA2XX_REG_ADCCFG) != INA228_ADC_RUN) {
    _write228(INA2XX_REG_ADCCFG, INA228_ADC_RUN);
    // Was everything else as we left it?
    if (ours && same_range && same_cal) {
      // It was shut down by deepSleep(), which stored the charge. Clear the
      // counter so that nothing is counted twice.
      _write228(INA2XX_REG_CONFIG, INA228_CONFIG_RANGE | INA228_CONFIG_RSTACC);
      _write228(INA2XX_REG_CONFIG, INA228_CONFIG_RANGE);
    }
  }
  // New battery, or another sketch has used the chip: start over
  _need_guess = !(ours && same_range && same_cal);
}

/**************************************************************************/
/*!
    @brief  Waits until the INA228 has made a measurement that started after
            now, so that it shows the Feather awake and not asleep. About 40 ms,
            and never more than about 200 ms if something is wrong.

            Internal. Called by read().
    @return Nothing
*/
/**************************************************************************/
void Solar_Featherwing::_waitINA228(void) {
  // Bit 1 = measurement ready. Reading the register clears it.
  _read228(INA2XX_REG_DIAGALRT);
  for (uint8_t i = 0; i < 2; i++) { // the first one may have started earlier
    uint32_t start = millis();
    // Wait while it is not ready, but give up after 100 ms
    while (!(_read228(INA2XX_REG_DIAGALRT) & 0x0002) &&
           millis() - start < 100) {
      delay(2);
    }
  }
}

/**************************************************************************/
/*!
    @brief  Reads a 16-bit register straight from the INA228. For the registers
            that the Adafruit library has no function for.

            Internal. Only works after begin() has found the chip.
    @param  reg Register address, INA2XX_REG_...
    @return The content of the register
*/
/**************************************************************************/
uint16_t Solar_Featherwing::_read228(uint8_t reg) {
  Adafruit_BusIO_Register r(_dev228, reg, 2, MSBFIRST);
  return (uint16_t)r.read();
}

/**************************************************************************/
/*!
    @brief  Writes a 16-bit register straight to the INA228. The opposite of
            _read228().

            Internal. Only works after begin() has found the chip.
    @param  reg Register address, INA2XX_REG_...
    @param  value What to write
    @return Nothing
*/
/**************************************************************************/
void Solar_Featherwing::_write228(uint8_t reg, uint16_t value) {
  Adafruit_BusIO_Register r(_dev228, reg, 2, MSBFIRST);
  r.write(value, 2);
}

/**************************** Optional booster ******************************/

/**************************************************************************/
/*!
    @brief  Turns the optional booster on, if there is enough power for it, and
            waits until its output is up. The booster is the extra board on the
            Wing's EN hole, for things like servos that need a higher voltage.

            Looks at the latest read(), so call that first. Turn it off with
            boosterOff() as soon as the job is done.
    @param  even_if_low True = turn it on whatever the battery says. Normally
            left out
    @return True if it is on. False if the battery is below
            settings.booster_min_volts with no solar or USB, or if
            settings.use_booster is false
*/
/**************************************************************************/
bool Solar_Featherwing::boosterOn(bool even_if_low) {
  // Are we told to leave the booster pin alone?
  if (!settings.use_booster) {
    return false;
  }
  // Is the battery too low, with nothing else to help, and may we say no?
  if (!even_if_low && !sourcePresent() &&
      !(reading.battery_V >= settings.booster_min_volts)) {
    return false;
  }
  digitalWrite(SOLARWING_BOOSTER_PIN, LOW); // LOW = on!
  _booster_on = true;
  delay(settings.booster_settle_ms);
  return true;
}

/**************************************************************************/
/*!
    @brief  Turns the booster off. Call it when the job is done. begin() and
            deepSleep() also call it, so the booster is off after a start and
            during a normal sleep. Safe to call if there is no booster.
    @return Nothing
*/
/**************************************************************************/
void Solar_Featherwing::boosterOff(void) {
  _booster_on = false;
  pinMode(SOLARWING_BOOSTER_PIN, INPUT);
  // Are we told to leave the booster pin alone?
  if (!settings.use_booster) {
    return; // undriven is off too, the Wing pulls the pin up
  }
  // In this order the pin never goes low on the way
  digitalWrite(SOLARWING_BOOSTER_PIN, HIGH);
  pinMode(SOLARWING_BOOSTER_PIN, OUTPUT);
}

/******************************* NeoPixel ***********************************/

/**************************************************************************/
/*!
    @brief  Uses your own NeoPixel colours in batteryColor() and showStatus(),
            instead of the ones built in. Call it once in setup(). The table is
            not copied, so make it a global one, as in example 2.
    @param  table Your colours, highest voltage first. The last line should have
            0 volts, so that there is always a match
    @param  count Number of lines in the table
    @return Nothing
*/
/**************************************************************************/
void Solar_Featherwing::setColors(const solarwing_color_t *table,
                                  uint8_t count) {
  _colors = table;
  _color_count = count;
}

/**************************************************************************/
/*!
    @brief  Finds the colour for a battery voltage in the colour table. Used by
            showStatus(), and useful if you want to show the colour in your own
            way.
    @param  volts Battery voltage
    @return A line in the table, with color and name. The last line if the
            voltage is lower than all of them
*/
/**************************************************************************/
const solarwing_color_t *Solar_Featherwing::batteryColor(float volts) {
  const solarwing_color_t *table = _color_count ? _colors : default_colors;
  uint8_t count = _color_count
                      ? _color_count
                      : sizeof(default_colors) / sizeof(default_colors[0]);
  for (uint8_t i = 0; i < count; i++) {
    // Is the voltage high enough for this line? The first match is the right
    // one, because the highest voltage comes first.
    if (volts >= table[i].min_volts) {
      return &table[i];
    }
  }
  return &table[count - 1];
}

/**************************************************************************/
/*!
    @brief  Flashes the battery's colour on the NeoPixel: once normally, twice
            when the battery is charging. It then goes dark again to save power.
            Shows the latest read(), so call that first. Does nothing on boards
            without a NeoPixel.
    @param  flash_ms Length of each flash in milliseconds. Normally left out
    @return Nothing
*/
/**************************************************************************/
void Solar_Featherwing::showStatus(uint16_t flash_ms) {
// Is there a NeoPixel?
#if SOLARWING_HAS_NEOPIXEL
  uint8_t flashes = reading.battery_mA > settings.current_mA ? 2 : 1;
  for (uint8_t i = 0; i < flashes; i++) {
    // Is this the second flash? Then make a pause first.
    if (i > 0) {
      delay(150);
    }
    setPixel(batteryColor(reading.battery_V)->color);
    delay(flash_ms);
    setPixel(0);
  }
#else
  (void)flash_ms;
#endif
}

/**************************************************************************/
/*!
    @brief  Sets the NeoPixel to any colour and leaves it on. On boards with a
            power pin for it, that is turned on and off too, because a dark
            NeoPixel still takes about 1 mA. Does nothing on boards without a
            NeoPixel.

            Used by showStatus(), begin() and deepSleep(), and free to use in
            your sketch.
    @param  color 0xRRGGBB, 0 = off
    @return Nothing
*/
/**************************************************************************/
void Solar_Featherwing::setPixel(uint32_t color) {
// Is there a NeoPixel?
#if SOLARWING_HAS_NEOPIXEL
// Does it have its own power pin?
#if defined(NEOPIXEL_POWER)
  // Any colour? Then the power must come on first.
  if (color) {
    pinMode(NEOPIXEL_POWER, OUTPUT);
    digitalWrite(NEOPIXEL_POWER, NEOPIXEL_POWER_ON);
    delay(1);
  }
#endif
  pixel.begin();
  pixel.setBrightness(settings.led_brightness);
  pixel.setPixelColor(0, color);
  pixel.show();
// Does it have its own power pin?
#if defined(NEOPIXEL_POWER)
  // Off? Then cut the power as well.
  if (!color) {
    delay(1);
    digitalWrite(NEOPIXEL_POWER, !NEOPIXEL_POWER_ON);
  }
#endif
#else
  (void)color;
#endif
}

/******************************* Deep sleep *********************************/

/**************************************************************************/
/*!
    @brief  Shuts things down and sleeps. The last thing to call when your
            sketch has done its work.

            ESP32: this never returns. The board restarts from setup() after the
            sleep, and only variables marked RTC_DATA_ATTR are kept.

            M0/M4: this returns after the sleep, and your sketch carries on with
            all its variables.

            If measure-then-sleep is the last thing in loop(), the same sketch
            works for both.
    @param  seconds How long to sleep
    @param  what What to shut down: SOLARWING_OFF_... added together, or one of
            the SOLARWING_SLEEP_... sets in the header. Left out = everything
            except charge counting
    @return Nothing, and on the ESP32 it does not return at all
*/
/**************************************************************************/
void Solar_Featherwing::deepSleep(uint32_t seconds, uint8_t what) {
  // --- Things that are told over I2C. Must come before the I2C power goes ---
  // Should the Feather's gauge chip sleep?
  if (what & SOLARWING_OFF_GAUGE) {
    _gaugeSleep();
  }
  // Should the solar monitor stay on? read() left it shut down.
  if (_found226 && !(what & SOLARWING_OFF_INA226)) {
    _ina226.startContinuous(); // left on, as asked
  }
  // Should the battery monitor be shut down?
  if (_found228 && (what & SOLARWING_OFF_INA228)) {
    // Store the charge, since the counter stops. What happens during the sleep
    // is not seen, so the value is no longer exact.
    // Is there a charge to store?
    if (!_need_guess) {
      setCharge_mAh(getCharge_mAh(), false);
    }
    _write228(INA2XX_REG_ADCCFG, INA228_ADC_SHUTDOWN);
  }

  // --- Things on power pins ---
  bool keep_booster = _booster_on && !(what & SOLARWING_OFF_BOOSTER);
  // Should the booster be off?
  if (!keep_booster) {
    boosterOff();
    // Let go of the pin. The Wing pulls it up, which keeps the booster off.
    pinMode(SOLARWING_BOOSTER_PIN, INPUT);
  }
  // Should the NeoPixel be off?
  if (what & SOLARWING_OFF_NEOPIXEL) {
    setPixel(0);
  }

// From here the two chip families differ: ESP32 first, M0 and M4 below
#if defined(ARDUINO_ARCH_ESP32)
  bool keep_i2c = !(what & SOLARWING_OFF_I2C_POWER);
  bool keep_pixel = !(what & SOLARWING_OFF_NEOPIXEL);
// Do the NeoPixel and I2C share one power pin?
#if defined(NEOPIXEL_I2C_POWER)
  // ESP32 V2: one pin feeds both, so it goes off only if both may go off
  keep_i2c = keep_i2c || keep_pixel;
#endif
  // May the I2C power go off?
  if (!keep_i2c) {
    _wire->end(); // or the I2C pins would feed the switched-off parts
    _powerI2C(false);
  }

  // In deep sleep the ESP32 lets go of its pins, and everything on a power pin
  // goes off by itself. What should stay on has to be locked.
  // Should the booster stay on?
  if (keep_booster) {
    gpio_hold_en((gpio_num_t)SOLARWING_BOOSTER_PIN);
  }
// Does this board have a power pin for I2C?
#if defined(SOLARWING_I2C_POWER_PIN)
  // Should the I2C power stay on?
  if (keep_i2c) {
// Plain ESP32-S2: remember which level means on, see _powerI2C()
#if defined(ARDUINO_ADAFRUIT_FEATHER_ESP32S2)
    i2c_on_level = digitalRead(SOLARWING_I2C_POWER_PIN);
#endif
    gpio_hold_en((gpio_num_t)SOLARWING_I2C_POWER_PIN);
  }
#endif
// Does this board have a power pin for the NeoPixel?
#if defined(NEOPIXEL_POWER)
  // Should the NeoPixel keep its power?
  if (keep_pixel) {
    gpio_hold_en((gpio_num_t)NEOPIXEL_POWER);
  }
#endif
  // Is any pin locked? The locks also have to be allowed during deep sleep.
  if (keep_booster || keep_i2c || keep_pixel) {
    gpio_deep_sleep_hold_en();
  }

  Serial.flush();
  esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000ULL);
  esp_deep_sleep_start(); // good night. Wakes up in setup()

#elif defined(ARDUINO_ARCH_SAMD)
  // USB can't run in standby. The serial port disappears from the computer
  // while we sleep. To upload a new sketch: double-tap the RST button first.
  Serial.flush();
  USBDevice.detach();

  // The watchdog timer can sleep for 16 s at most, so nap several times
  uint32_t left_ms = seconds * 1000UL;
  while (left_ms > 0) {
    uint32_t slept = Watchdog.sleep(left_ms > 16000 ? 16000 : (int)left_ms);
    left_ms = slept < left_ms ? left_ms - slept : 0;
  }

  USBDevice.attach();
  // Is there a battery monitor?
  if (_found228) {
    _startINA228(); // carries on, or restarts the counter if it was shut down
  }
  // Was the booster off? Then drive the pin again, as before the sleep.
  if (!keep_booster) {
    boosterOff();
  }
#endif
}

/******************************* I2C power **********************************/

/**************************************************************************/
/*!
    @brief  Switches the supply for the STEMMA QT connector, the TFT and the I2C
            pull-up resistors. Without it there is no I2C at all on the ESP32-S2
            and S3 boards. Does nothing on boards that have no such power pin.

            Internal. Called by begin(), pullupsFound() and deepSleep().
    @param  on True = on, false = off
    @return Nothing
*/
/**************************************************************************/
void Solar_Featherwing::_powerI2C(bool on) {
// Does this board have a power pin for I2C?
#if defined(SOLARWING_I2C_POWER_PIN)
// The plain ESP32-S2 needs special care
#if defined(ARDUINO_ADAFRUIT_FEATHER_ESP32S2)
  // The first ESP32-S2 Feathers have this pin the other way round. The board
  // package finds out at startup and turns the power on, so leave "on" to it.
  // An undriven pin is off on both kinds.
  // Turning it off?
  if (!on) {
    pinMode(SOLARWING_I2C_POWER_PIN, INPUT);
  }
#else
  pinMode(SOLARWING_I2C_POWER_PIN, OUTPUT);
  digitalWrite(SOLARWING_I2C_POWER_PIN, on ? HIGH : LOW);
#endif
  // Turning it on?
  if (on) {
    delay(2); // let the pull-ups come up
  }
#else
  (void)on;
#endif
}

/**************************************************************************/
/*!
    @brief  Checks if there are pull-up resistors on the I2C pins. I2C does not
            work without them, and several Feathers have none of their own.

            It turns on the weak pull-downs inside the chip (about 45k). Real
            pull-ups of 2.2k to 10k easily win over those, so the pins still
            read high.

            Used by 01_solar_test. Call it before begin(), because it takes over
            the I2C pins for a moment.
    @return True if both SDA and SCL are pulled up
*/
/**************************************************************************/
bool Solar_Featherwing::pullupsFound(void) {
  _powerI2C(true);
  pinMode(SDA, INPUT_PULLDOWN);
  pinMode(SCL, INPUT_PULLDOWN);
  delay(5);
  bool found = digitalRead(SDA) == HIGH && digitalRead(SCL) == HIGH;
  pinMode(SDA, INPUT);
  pinMode(SCL, INPUT);
  return found;
}
