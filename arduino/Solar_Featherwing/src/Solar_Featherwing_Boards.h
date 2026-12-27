/*!
 * @file Solar_Featherwing_Boards.h
 *
 * What differs between the Feather boards, collected in one place.
 *
 * You pick the board in the Arduino IDE (Tools -> Board). The macros below then
 * select the right pins by themselves, so the sketches need no changes.
 *
 * Board                    Booster  LOAD voltage      NeoPixel  I2C pull-ups
 *                          pin      read with                   on the Feather
 * -----------------------  -------  ----------------  --------  --------------
 * ESP32-S2                 11       I2C gauge chip    yes       yes, switched
 * ESP32-S2 TFT             11       I2C gauge chip    yes       yes, switched
 * ESP32-S2 Reverse TFT     11       I2C gauge chip    yes       yes, switched
 * ESP32-S3 (all four)      11       I2C gauge chip    yes       yes, switched
 * ESP32 V2                 27       A13, divide by 2  yes       NO  (1)
 * HUZZAH32                 27       A13, divide by 2  none      NO  (1)
 * M0 Basic / M0 WiFi       11       A7 = D9, / 2 (2)  none      NO  (1)
 * M0 Express               11       A7 = D9, / 2 (2)  yes       NO  (1)
 * M4 Express               11       A6, divide by 2   yes       NO  (1)
 *
 * "Switched" pull-ups hang on the STEMMA QT / TFT supply, which has its own
 * power pin (TFT_I2C_POWER or PIN_I2C_POWER). With that supply off there is no
 * I2C at all, so begin() turns it on before it talks to the Wing.
 *
 * (1) These need pull-up resistors: fit R13 and R14 (4.7k) on the Wing, or
 *     connect any breakout that has its own. 01_solar_test checks for them.
 * (2) Pin 9 is shared with the battery divider on the M0. Don't use D9 for a
 *     button or an output in the same sketch.
 *
 * MIT license, all text here must be included in any redistribution.
 */
#ifndef SOLAR_FEATHERWING_BOARDS_H
#define SOLAR_FEATHERWING_BOARDS_H

#include "Arduino.h"

/************************* Which Feather is it? *****************************/

// The Arduino IDE defines one of these names, depending on Tools -> Board
#if defined(ARDUINO_ADAFRUIT_FEATHER_ESP32S2)
#define SOLARWING_BOARD_NAME "Feather ESP32-S2"
#elif defined(ARDUINO_ADAFRUIT_FEATHER_ESP32S2_TFT)
#define SOLARWING_BOARD_NAME "Feather ESP32-S2 TFT"
#elif defined(ARDUINO_ADAFRUIT_FEATHER_ESP32S2_REVTFT)
#define SOLARWING_BOARD_NAME "Feather ESP32-S2 Reverse TFT"
#elif defined(ARDUINO_ADAFRUIT_FEATHER_ESP32S3)
#define SOLARWING_BOARD_NAME "Feather ESP32-S3 (PSRAM)"
#elif defined(ARDUINO_ADAFRUIT_FEATHER_ESP32S3_NOPSRAM)
#define SOLARWING_BOARD_NAME "Feather ESP32-S3 (no PSRAM)"
#elif defined(ARDUINO_ADAFRUIT_FEATHER_ESP32S3_TFT)
#define SOLARWING_BOARD_NAME "Feather ESP32-S3 TFT"
#elif defined(ARDUINO_ADAFRUIT_FEATHER_ESP32S3_REVTFT)
#define SOLARWING_BOARD_NAME "Feather ESP32-S3 Reverse TFT"
#elif defined(ARDUINO_ADAFRUIT_FEATHER_ESP32_V2)
#define SOLARWING_BOARD_NAME "Feather ESP32 V2"
#elif defined(ARDUINO_FEATHER_ESP32)
#define SOLARWING_BOARD_NAME "HUZZAH32"
#elif defined(ADAFRUIT_FEATHER_M0_EXPRESS)
#define SOLARWING_BOARD_NAME "Feather M0 Express"
#elif defined(ADAFRUIT_FEATHER_M0)
#define SOLARWING_BOARD_NAME "Feather M0"
#elif defined(ADAFRUIT_FEATHER_M4_EXPRESS)
#define SOLARWING_BOARD_NAME "Feather M4 Express"
#else
// To add a board: give it a name above, then check each section below.
// Note: the nRF52840 *Sense* can't be used. Its humidity sensor sits at 0x44,
// the same I2C address as the battery monitor on the Wing.
#error "Solar Featherwing: this board is not set up in Solar_Featherwing_Boards.h"
#endif

/************************** Optional booster ********************************/

// The Wing uses the pin at the Feather's "D11" position. On the two original
// ESP32 Feathers that position carries GPIO 27.
#if defined(ARDUINO_ADAFRUIT_FEATHER_ESP32_V2) || defined(ARDUINO_FEATHER_ESP32)
#define SOLARWING_BOOSTER_PIN 27
#else
#define SOLARWING_BOOSTER_PIN 11
#endif

/*************** Feather's battery monitor (sees LOAD here) *****************/

// The S2 and S3 boards have a fuel gauge chip on I2C: a MAX17048 (0x36), or an
// LC709203F (0x0B) on some earlier ones. The others have two equal resistors,
// so the analog pin sees half of the voltage.
#if defined(ARDUINO_ADAFRUIT_FEATHER_ESP32_V2) || defined(ARDUINO_FEATHER_ESP32)
#define SOLARWING_LOAD_PIN A13
#elif defined(ADAFRUIT_FEATHER_M4_EXPRESS)
#define SOLARWING_LOAD_PIN A6
#elif defined(ARDUINO_ARCH_SAMD)
#define SOLARWING_LOAD_PIN A7
#else
#define SOLARWING_LOAD_GAUGE 1
#endif

/******************* Power pin for STEMMA QT, TFT and I2C *******************/

// The board packages use different names for this pin. Which one is there?
#if defined(TFT_I2C_POWER) // the four TFT boards
#define SOLARWING_I2C_POWER_PIN TFT_I2C_POWER
#elif defined(PIN_I2C_POWER) // ESP32-S2 and ESP32-S3 without a display
#define SOLARWING_I2C_POWER_PIN PIN_I2C_POWER
#elif defined(NEOPIXEL_I2C_POWER) // ESP32 V2: NeoPixel and STEMMA QT share one pin
                                  // (S2/S3: NeoPixel has its own, NEOPIXEL_POWER)
#define SOLARWING_I2C_POWER_PIN NEOPIXEL_I2C_POWER
#endif

/******************************* NeoPixel ***********************************/

// Does the board package name a NeoPixel pin? Then there is one.
#if defined(PIN_NEOPIXEL)
#define SOLARWING_HAS_NEOPIXEL 1
#else
#define SOLARWING_HAS_NEOPIXEL 0 // HUZZAH32, M0 Basic and M0 WiFi have none
#endif

/***************** Are there I2C pull-ups on the Feather? *******************/

// The boards with a gauge chip are also the ones with pull-ups
#if defined(SOLARWING_LOAD_GAUGE) // = all S2 and S3 boards
#define SOLARWING_FEATHER_HAS_PULLUPS 1
#else
#define SOLARWING_FEATHER_HAS_PULLUPS 0
#endif

/****************** Variables that survive deep sleep ***********************/

// ESP32: deep sleep is a restart, and only RTC memory keeps its content.
//        RTC_DATA_ATTR (from the ESP32 board package) puts a variable there.
// M0/M4: standby keeps all RAM and carries on where it was. Nothing needed, so
//        RTC_DATA_ATTR is empty here and the same sketch works on all boards.
#if !defined(ARDUINO_ARCH_ESP32) && !defined(RTC_DATA_ATTR)
#define RTC_DATA_ATTR
#endif

#endif // SOLAR_FEATHERWING_BOARDS_H
