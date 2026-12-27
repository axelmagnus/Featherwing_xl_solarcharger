/*!
 * @file Solar_Featherwing.h
 *
 * Arduino library for the Solar Featherwing, a solar charger and power monitor
 * for Adafruit Feather boards:
 * https://github.com/axelmagnus/Featherwing_xl_solarcharger
 *
 * What is on the Wing:
 *   INA228 at 0x44  battery voltage, current and charge. Positive = charging.
 *                   Runs from the battery, so it keeps counting while the
 *                   Feather sleeps.
 *   INA226 at 0x41  solar voltage and current. Runs from the Feather's 3V pin.
 *   BQ24074         charger. Its output, LOAD, feeds the Feather's BAT pin.
 *   D11 position    low = optional booster on, high or not driven = off.
 *
 * MIT license, all text here must be included in any redistribution.
 */
#ifndef SOLAR_FEATHERWING_H
#define SOLAR_FEATHERWING_H

#include "Arduino.h"
#include <Adafruit_INA228.h>
#include <Wire.h>

#include "Solar_Featherwing_Boards.h"
#include "Solar_Featherwing_INA226.h"

#define SOLARWING_INA228_ADDR 0x44 ///< Battery monitor
#define SOLARWING_INA226_ADDR 0x41 ///< Solar monitor

/*!
 * What to shut down in deep sleep. Add them together, for example:
 *   wing.deepSleep(300, SOLARWING_OFF_INA226 | SOLARWING_OFF_BOOSTER);
 * Whatever you leave out stays ON during the sleep.
 *
 * The savings are data sheet typicals, not measured on this board.
 */
enum {
  /// Solar monitor. Saves about 330 uA. Nothing is lost: it only measures when
  /// the Feather asks.
  SOLARWING_OFF_INA226 = 0x01,
  /// Battery monitor. Saves about 640 uA, but it stops counting charge, so the
  /// state of charge is only a guess until the battery has been full again.
  SOLARWING_OFF_INA228 = 0x02,
  /// The Feather's own MAX17048 or LC709203F, if it has one. Saves about 20 uA.
  /// Costs 0.3 s longer awake after each sleep, so only for long sleeps.
  SOLARWING_OFF_GAUGE = 0x04,
  /// NeoPixel. About 1 mA even when it is dark, on boards that can cut its
  /// power (all ESP32-S2, S3 and V2).
  SOLARWING_OFF_NEOPIXEL = 0x08,
  /// STEMMA QT connector, TFT and I2C pull-ups. Leave it on only if something
  /// connected there must keep running. The Wing's monitors are NOT on this
  /// supply, so this does not turn them off.
  SOLARWING_OFF_I2C_POWER = 0x10,
  /// The optional booster on the EN hole. If you leave it on, begin() still
  /// turns it off after the sleep on the ESP32 boards.
  SOLARWING_OFF_BOOSTER = 0x20,

  /// Everything off except the charge counting. The normal choice.
  SOLARWING_SLEEP_COUNTING = SOLARWING_OFF_INA226 | SOLARWING_OFF_NEOPIXEL |
                             SOLARWING_OFF_I2C_POWER | SOLARWING_OFF_BOOSTER,
  /// Everything off. Lowest current, but no charge counting.
  SOLARWING_SLEEP_LOWEST =
      SOLARWING_SLEEP_COUNTING | SOLARWING_OFF_INA228 | SOLARWING_OFF_GAUGE
};

/*! Where the power comes from right now */
typedef enum {
  SOLARWING_SOURCE_UNKNOWN, ///< No reading yet
  SOLARWING_SOURCE_BATTERY, ///< Running on the battery alone
  SOLARWING_SOURCE_SOLAR,   ///< The panel (or a DC adapter in its jack)
  SOLARWING_SOURCE_USB,     ///< The Feather's USB port
  SOLARWING_SOURCE_SHARED,  ///< The source is too weak, the battery helps out
} solarwing_source_t;

/*! One step on the NeoPixel colour scale */
typedef struct {
  float min_volts; ///< Used when the battery is at or above this voltage
  uint32_t color;  ///< 0xRRGGBB
  const char *name; ///< For printing
} solarwing_color_t;

/*! All the limits. Change them in your sketch BEFORE calling begin(). */
typedef struct {
  // --- Your battery ---
  float battery_mAh = 1500;   ///< Capacity printed on the battery
  float battery_ohms = 0.15;  ///< Inner resistance, for the first guess only

  // --- Full and empty: the two points where the charge count is corrected ---
  float full_volts = 4.15;    ///< Full = at least this voltage...
  float full_max_mA = 110;    ///< ...and less than this going in. The charger
                              ///< stops at about 100 mA (50 mA if JP1 is cut,
                              ///< use 55 then)
  float empty_volts = 3.20;   ///< Empty = at or below this voltage...
  float empty_max_mA = 200;   ///< ...with no more than this load on it

  // --- Finding the power source ---
  float load_margin_V = 0.10; ///< LOAD this far above the battery = a source
  float current_mA = 5;       ///< Battery or solar current below this = none

  // --- Optional booster ---
  bool use_booster = true;        ///< False = never touch the D11 pin, so that
                                  ///< something else can use it
  float booster_min_volts = 3.50; ///< Refuse to start it on battery below this
  uint16_t booster_settle_ms = 50; ///< Wait for its output to come up

  // --- NeoPixel ---
  uint8_t led_brightness = 20; ///< 0-255
} solarwing_settings_t;

/*! Everything that read() finds out */
typedef struct {
  float battery_V;     ///< Battery voltage (INA228)
  float battery_mA;    ///< Battery current, positive = charging (INA228)
  float board_C;       ///< Temperature inside the INA228, roughly the board's
  float solar_V;       ///< Panel voltage (INA226)
  float solar_mA;      ///< Panel current (INA226)
  float load_V;        ///< LOAD, from the Feather's battery monitor. 0 = none
  float charge_mAh;    ///< Charge left in the battery
  float percent;       ///< The same as a percentage of battery_mAh
  bool percent_exact;  ///< False until the battery has been full (or empty) once
  solarwing_source_t source; ///< Where the power comes from
} solarwing_reading_t;

/*!
 *  @brief  The Solar Featherwing. Make one of these in your sketch.
 *
 *  The short version is here. Solar_Featherwing.cpp has a longer description
 *  before each function: what it does, what it returns and when to use it.
 */
class Solar_Featherwing {
public:
  solarwing_settings_t settings; ///< Limits, change before begin()
  solarwing_reading_t reading = {}; ///< Filled in by read()
  Adafruit_INA228 ina228;        ///< The battery monitor, for direct use

  /// Set everything up. Call once in setup(). False = no battery monitor
  bool begin(TwoWire *theWire = &Wire);
  /// Measure everything, results in `reading`. False = no battery monitor
  bool read(void);

  // State of charge
  /// Charge left in the battery, in mAh
  float getCharge_mAh(void); // 0 before the first read() with a new battery
  /// Say how much charge the battery holds right now
  void setCharge_mAh(float mAh, bool exact = true);

  // Power source
  /// The power source as text, such as "solar"
  const __FlashStringHelper *sourceName(void);
  /// Work out the source from any readings. read() does it for you
  static solarwing_source_t findSource(const solarwing_reading_t &r,
                                       const solarwing_settings_t &s);
  /// True if solar or USB carries the whole load
  bool sourcePresent(void);

  // Optional booster
  /// Turn the booster on. False = it said no, the battery is low
  bool boosterOn(bool even_if_low = false);
  /// Turn the booster off
  void boosterOff(void);

  // NeoPixel
  /// Use your own table of colours
  void setColors(const solarwing_color_t *table, uint8_t count);
  /// Find the colour for a voltage
  const solarwing_color_t *batteryColor(float volts);
  /// Flash the battery's colour, twice when charging
  void showStatus(uint16_t flash_ms = 50);
  /// Set the NeoPixel to any 0xRRGGBB, 0 = off
  void setPixel(uint32_t color);

  // Deep sleep
  /// Shut down and sleep. Does not return on the ESP32 boards
  void deepSleep(uint32_t seconds, uint8_t what = SOLARWING_SLEEP_COUNTING);

  // Help for the test sketch
  /// True if the I2C pins have pull-up resistors. Call before begin()
  static bool pullupsFound(void);
  /// Did begin() find the battery monitor?
  bool foundINA228(void) { return _found228; } ///< @return True if it answers
  /// Did begin() find the solar monitor?
  bool foundINA226(void) { return _found226; } ///< @return True if it answers

private:
  /// Switch the supply for STEMMA QT, TFT and the I2C pull-ups
  static void _powerI2C(bool on);
  /// Start the INA228, or carry on if it is counting
  void _startINA228(void);
  /// Wait for a fresh measurement
  void _waitINA228(void);
  /// Correct the count when full or empty, guess for a new battery
  void _correctCharge(void);
  /// LOAD voltage from the Feather's own battery monitor
  float _readLoad(void);
  /// Find the Feather's gauge chip and wake it
  void _gaugeBegin(void);
  /// Put the gauge chip to sleep
  void _gaugeSleep(void);
  /// Read an INA228 register
  uint16_t _read228(uint8_t reg);
  /// Write an INA228 register
  void _write228(uint8_t reg, uint16_t value);

  TwoWire *_wire = NULL;
  Adafruit_I2CDevice *_dev228 = NULL;
  Adafruit_I2CDevice *_devGauge = NULL;
  Solar_Featherwing_INA226 _ina226;
  const solarwing_color_t *_colors = NULL;
  uint8_t _color_count = 0;
  uint8_t _gauge = 0; // I2C address of the Feather's gauge chip, 0 = none
  bool _found228 = false;
  bool _found226 = false;
  bool _booster_on = false;
  bool _need_guess = false; // no stored charge: guess it from the voltage
};

#endif // SOLAR_FEATHERWING_H
