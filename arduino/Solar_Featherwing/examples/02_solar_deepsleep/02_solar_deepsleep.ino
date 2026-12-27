/*!
 * @file 02_solar_deepsleep.ino
 *
 * Wake up, measure, do a small job, flash the NeoPixel and go back to sleep.
 * Shows how to choose what is shut down during the sleep, and measures what
 * the sleep really costs.
 *
 * Run 01_solar_test first to see that everything works.
 *
 * Uploading to a sleeping Feather: its USB port is gone while it sleeps.
 *   ESP32-S2 / S3:       hold BOOT (D0 on the TFT boards), tap RESET, let go
 *   M0 / M4:             double-tap RESET
 *   ESP32 V2, HUZZAH32:  nothing special, just upload
 *
 * MIT license, all text here must be included in any redistribution.
 */
#include <Solar_Featherwing.h>

/************************ Change these to suit you **************************/

#define BATTERY_MAH 1500 // capacity printed on your battery, or better: the
                         // result from 04_battery_tuning

// SAFETY: look these two up before you connect a battery! Charging too fast can
// set a LiPo on fire. The code can't limit the current, only JP1 on the Wing can.
#define BATTERY_MAX_CHARGE_C 1.0 // "max charge current" in the battery's
                                 // datasheet. Can't find it? Use 0.5
#define JP1_CUT 0 // 0 = as built, charges at about 1 A. 1 = JP1 cut, about 0.5 A

// The compiler only knows the numbers you typed above. It stops here if they
// don't match (10 % margin for the charger's tolerance)
static_assert(BATTERY_MAH *BATTERY_MAX_CHARGE_C >= (JP1_CUT ? 550 : 1100),
              "The Wing charges too fast for this battery! Cut JP1, see README");

#define SLEEP_SECONDS 300      // normal time between wake-ups
#define SLEEP_SECONDS_LOW 3600 // when the battery is low
#define LOW_BATTERY_VOLTS 3.40 // low battery = below this

// What to shut down in deep sleep. Pick ONE of these, or make your own mix.
// "Off" adds up to the lowest current, see the README for estimates.

// 1. Normal: all off, but the INA228 keeps counting charge (about 0.7 mA)
#define SLEEP_CHOICE SOLARWING_SLEEP_COUNTING

// 2. Lowest: the INA228 off too (about 0.06 mA). The state of charge is then
//    only a guess until the battery has been full again.
// #define SLEEP_CHOICE SOLARWING_SLEEP_LOWEST

// 3. Your own mix. | adds a flag, & ~ takes one away. This one keeps the STEMMA
//    QT connector powered, for a sensor that must not lose power:
// #define SLEEP_CHOICE (SOLARWING_SLEEP_COUNTING & ~SOLARWING_OFF_I2C_POWER)

// Is there a booster on the Wing's EN hole? 1 = yes, 0 = no
#define USE_BOOSTER 0

// NeoPixel colours, highest voltage first: { from volts, 0xRRGGBB, name }
// The voltage is a little higher while charging and lower under load.
const solarwing_color_t colors[] = {
    {4.10, 0x0000FF, "blue"},   // full
    {3.90, 0x00FF60, "teal"},   //
    {3.70, 0x00FF00, "green"},  // good
    {3.55, 0xFFB000, "yellow"}, //
    {3.40, 0xFF4000, "orange"}, // getting low
    {0.00, 0xFF0000, "red"},    // low: charge it
};

/************************ Example Starts Here *******************************/

Solar_Featherwing wing;

// These survive the sleep. On the ESP32 they sit in RTC memory.
RTC_DATA_ATTR uint32_t wakeups = 0;
RTC_DATA_ATTR float charge_before_sleep = 0;
RTC_DATA_ATTR uint32_t slept_seconds = 0;

/**************************************************************************/
/*!
    @brief  Gets the Wing ready. On the ESP32 boards this runs after EVERY
            sleep, so it is kept quick. On M0 and M4 it runs only at power-up or
            RESET.
    @return Nothing
*/
/**************************************************************************/
void setup() {
// Is it an ESP32? They can run slower to save power.
#if defined(ARDUINO_ARCH_ESP32)
  setCpuFrequencyMhz(80); // plenty for this, and uses less than 240 MHz
#endif
  Serial.begin(115200);

  // Only at power-up: some time to open the Serial Monitor, or to upload a new
  // sketch before the first sleep
  // Is this the first start since power-up?
  if (wakeups == 0) {
    delay(5000);
    Serial.println(F("\nSolar Featherwing deep sleep"));
  }

  // All other limits are listed in Solar_Featherwing.h. Change them here,
  // before begin(). For example:
  wing.settings.battery_mAh = BATTERY_MAH;
  wing.settings.full_max_mA = JP1_CUT ? 55 : 110; // "full" = less than this
  wing.settings.use_booster = USE_BOOSTER; // 0 leaves the D11 pin alone
  // wing.settings.booster_min_volts = 3.60;
  // wing.settings.led_brightness = 5;
  wing.setColors(colors, sizeof(colors) / sizeof(colors[0]));

  // Did the battery monitor not answer?
  if (!wing.begin()) {
    Serial.println(F("No INA228. Is a battery connected to the Wing?"));
  }
}

/**************************************************************************/
/*!
    @brief  One round: measure, show the status, do your job, sleep.

            The ESP32 boards run this once and start over from setup() after the
            sleep. M0 and M4 come back here after deepSleep(). The result is the
            same.
    @return Nothing
*/
/**************************************************************************/
void loop() {
  wakeups++;
  Serial.print(F("\nWake-up "));
  Serial.println(wakeups);

  // Before read(), because read() may correct the charge
  printSleepCurrent();

  bool low = false;
  // Did we get new values?
  if (wing.read()) {
    printReading();
    wing.showStatus();
    low = wing.reading.battery_V < LOW_BATTERY_VOLTS && !wing.sourcePresent();
  }

  // ---- Your own code goes here: read a sensor, log something... ----

// Is there a booster on the Wing?
#if USE_BOOSTER
  // Enough battery for the booster?
  if (!low) {
    runBoosterJob();
  }
#endif

  // Save power when there is little left
  uint32_t seconds = low ? SLEEP_SECONDS_LOW : SLEEP_SECONDS;
  Serial.print(F("Sleeping for "));
  Serial.print(seconds);
  Serial.println(F(" s"));

  slept_seconds = seconds;
  charge_before_sleep = wing.getCharge_mAh();
  wing.deepSleep(seconds, SLEEP_CHOICE);
}

/**************************** Helper functions ******************************/

// Not needed without a booster
#if USE_BOOSTER
/**************************************************************************/
/*!
    @brief  Turns the booster on, does your job, and turns it off again. The
            booster is on only while there is work to do. In deep sleep and at
            start-up it is always off, the Wing takes care of that.

            Put your own code in the middle, such as moving a servo. Only
            included if USE_BOOSTER is 1, and only called when the battery is
            not low.
    @return Nothing
*/
/**************************************************************************/
void runBoosterJob() {
  // Did the booster say no, because the battery is too low?
  if (!wing.boosterOn()) { // checks the battery first
    Serial.println(F("Battery too low for the booster"));
    return;
  }
  Serial.println(F("Booster on"));

  // Move your servo here, for example:
  // servo.write(90);
  delay(500);

  wing.boosterOff();
  Serial.println(F("Booster off"));
}
#endif

/**************************************************************************/
/*!
    @brief  Prints the average battery current during the last sleep. The INA228
            counted all the time, so this is the true cost of the sleep. Turn
            off solar and USB to see what the sleep itself takes.

            Called by loop() after each wake-up, before wing.read(), because
            read() may correct the charge.
    @return Nothing
*/
/**************************************************************************/
void printSleepCurrent() {
  // Is there no sleep to look back on?
  if (slept_seconds == 0 || (SLEEP_CHOICE & SOLARWING_OFF_INA228)) {
    return; // first time, or the INA228 was off and saw nothing
  }
  float mAh = wing.getCharge_mAh() - charge_before_sleep;
  float mA = mAh * 3600.0 / slept_seconds;
  Serial.print(F("Average battery current while asleep: "));
  Serial.print(mA, 2); // negative = the battery was used
  Serial.println(F(" mA"));
}

/**************************************************************************/
/*!
    @brief  Prints the latest readings, and warns if the battery is charged too
            fast. Called by loop() after wing.read().
    @return Nothing
*/
/**************************************************************************/
void printReading() {
  // The compile-time check trusts what you typed. This one measures.
  // Is more current going in than the battery's datasheet allows?
  if (wing.reading.battery_mA > BATTERY_MAH * BATTERY_MAX_CHARGE_C) {
    Serial.println(F("WARNING: charging too fast for this battery! Unplug it"));
  }

  Serial.print(F("Battery:   "));
  Serial.print(wing.reading.battery_V, 3);
  Serial.print(F(" V, "));
  Serial.print(wing.reading.battery_mA, 1); // positive = charging
  Serial.println(F(" mA"));

  Serial.print(F("Charge:    "));
  Serial.print(wing.reading.percent, 1);
  Serial.print(F(" %, "));
  Serial.print(wing.reading.charge_mAh, 0);
  Serial.println(wing.reading.percent_exact ? F(" mAh") : F(" mAh (about)"));

  Serial.print(F("Solar:     "));
  Serial.print(wing.reading.solar_V, 2);
  Serial.print(F(" V, "));
  Serial.print(wing.reading.solar_mA, 1);
  Serial.println(F(" mA"));

  Serial.print(F("LOAD:      "));
  Serial.print(wing.reading.load_V, 2);
  Serial.print(F(" V, from "));
  Serial.println(wing.sourceName());
}
