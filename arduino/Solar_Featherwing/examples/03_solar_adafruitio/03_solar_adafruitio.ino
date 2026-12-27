/*!
 * @file 03_solar_adafruitio.ino
 *
 * Wake up, measure, send everything to Adafruit IO over WiFi, and go back to
 * deep sleep. Charge counting, power source, booster and NeoPixel included.
 *
 * Before you start:
 *   1. Run 01_solar_test to see that the Wing works.
 *   2. Copy config.example.h to config.h and fill in your WiFi and your
 *      Adafruit IO key. Git ignores config.h.
 *   3. Install the library "Adafruit IO Arduino" and what it asks for.
 *
 * WiFi: built in on all ESP32 boards. For M0 WiFi, or an M4 with an AirLift
 * FeatherWing, see config.example.h.
 *
 * Uploading to a sleeping Feather: its USB port is gone while it sleeps.
 *   ESP32-S2 / S3:       hold BOOT (D0 on the TFT boards), tap RESET, let go
 *   M0 / M4:             double-tap RESET
 *   ESP32 V2, HUZZAH32:  nothing special, just upload
 *
 * MIT license, all text here must be included in any redistribution.
 */

/************************** Configuration ***********************************/

// Is config.h missing? It holds your passwords, so it is not on GitHub.
#if !__has_include("config.h")
#error "Copy config.example.h to config.h and fill in your WiFi and IO key"
#endif
#include "config.h"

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

#define SLEEP_SECONDS 600      // normal time between updates
#define SLEEP_SECONDS_LOW 3600 // when the battery is low
#define LOW_BATTERY_VOLTS 3.40 // below this: no WiFi, just sleep
#define WIFI_TIMEOUT_S 20      // give up on WiFi or Adafruit IO after this long

// What to shut down in deep sleep. 02_solar_deepsleep explains the choices.
#define SLEEP_CHOICE SOLARWING_SLEEP_COUNTING

// Is there a booster on the Wing's EN hole? 1 = yes, 0 = no
#define USE_BOOSTER 0

// NeoPixel colours, highest voltage first: { from volts, 0xRRGGBB, name }
#include <Solar_Featherwing.h>
const solarwing_color_t colors[] = {
    {4.10, 0x0000FF, "blue"},   // full
    {3.90, 0x00FF60, "teal"},   //
    {3.70, 0x00FF00, "green"},  // good
    {3.55, 0xFFB000, "yellow"}, //
    {3.40, 0xFF4000, "orange"}, // getting low
    {0.00, 0xFF0000, "red"},    // low: charge it
};

/************************** Adafruit IO client ******************************/

#include <AdafruitIO_WiFi.h>

// Did you choose the AirLift FeatherWing in config.h?
#if defined(USE_AIRLIFT)
// A booster too? They need the same pin, so stop here.
#if USE_BOOSTER
#error "The AirLift FeatherWing uses D11 for BUSY. Set USE_BOOSTER to 0"
#endif
// Pins of the AirLift FeatherWing
#define AIRLIFT_CS 13
#define AIRLIFT_BUSY 11 // the Wing's booster pin!
#define AIRLIFT_RESET 12
AdafruitIO_WiFi io(IO_USERNAME, IO_KEY, WIFI_SSID, WIFI_PASS, AIRLIFT_CS,
                   AIRLIFT_BUSY, AIRLIFT_RESET, -1, &SPI);
#else
// For the M0 WiFi the library already knows the right pins (8, 7, 4 and 2)
AdafruitIO_WiFi io(IO_USERNAME, IO_KEY, WIFI_SSID, WIFI_PASS);
#endif

// Adafruit IO makes these feeds by itself the first time. That is 7 of the 10
// feeds in a free account. One update is 7 data points, and a free account can
// send 30 per minute.
AdafruitIO_Feed *feed_battery_v = io.feed("solar-battery-volts");
AdafruitIO_Feed *feed_battery_ma = io.feed("solar-battery-ma");
AdafruitIO_Feed *feed_percent = io.feed("solar-battery-percent");
AdafruitIO_Feed *feed_solar_v = io.feed("solar-panel-volts");
AdafruitIO_Feed *feed_solar_ma = io.feed("solar-panel-ma");
AdafruitIO_Feed *feed_load_v = io.feed("solar-load-volts");
AdafruitIO_Feed *feed_source = io.feed("solar-source");

/************************ Example Starts Here *******************************/

Solar_Featherwing wing;

// Survives deep sleep on the ESP32 boards, so we can tell a wake-up from a
// power-up. The M0 and M4 restart below, so there it is always 0.
RTC_DATA_ATTR uint32_t wakeups = 0;

/**************************************************************************/
/*!
    @brief  Does everything, once per wake-up: measures, sends the values to
            Adafruit IO if the battery is not low, and goes to deep sleep. All
            boards start from here again after the sleep.
    @return Nothing
*/
/**************************************************************************/
void setup() {
// Is it an ESP32? They can run slower to save power.
#if defined(ARDUINO_ARCH_ESP32)
  setCpuFrequencyMhz(80); // the lowest speed that WiFi works with
#endif
  Serial.begin(115200);

  // Some time to open the Serial Monitor or to upload a new sketch
  // Is this the first start since power-up?
  if (wakeups == 0) {
    delay(5000);
  }
  wakeups++;
  Serial.println(F("\nSolar Featherwing + Adafruit IO"));

  // --- 1. Measure first, with WiFi still off ---
  // WiFi uses a lot of current, which would disturb the readings
  wing.settings.battery_mAh = BATTERY_MAH;
  wing.settings.full_max_mA = JP1_CUT ? 55 : 110; // "full" = less than this
  wing.settings.use_booster = USE_BOOSTER; // 0 leaves the D11 pin alone
  wing.setColors(colors, sizeof(colors) / sizeof(colors[0]));
  bool ok = wing.begin() && wing.read();

  bool low = false;
  // Did we get new values?
  if (ok) {
    printReading();
    wing.showStatus();
    low = wing.reading.battery_V < LOW_BATTERY_VOLTS && !wing.sourcePresent();
  } else {
    Serial.println(F("No INA228. Is a battery connected to the Wing?"));
  }

// Is there a booster on the Wing?
#if USE_BOOSTER
  // Did the measurement work, and is there enough battery?
  if (ok && !low) {
    runBoosterJob();
  }
#endif

  // --- 2. Send, but only if there is something to send and power for it ---
  // Is the battery low? WiFi would drain it even more.
  if (low) {
    Serial.println(F("Low battery: WiFi stays off"));
  } else if (ok) {
    // Not low, and there are values to send
    // Did we get a connection? If not, skip it this time.
    if (connectIO()) {
      sendReading();
    }
    wifiOff();
  }

  // --- 3. Sleep ---
  uint32_t seconds = low ? SLEEP_SECONDS_LOW : SLEEP_SECONDS;
  Serial.print(F("Sleeping for "));
  Serial.print(seconds);
  Serial.println(F(" s"));
  wing.deepSleep(seconds, SLEEP_CHOICE);

  // The ESP32 boards never get here: they restart after the sleep. Make the M0
  // and M4 do the same, so WiFi starts fresh. The charge count is safe in the
  // INA228.
#if defined(ARDUINO_ARCH_SAMD)
  NVIC_SystemReset();
#endif
}

/**************************************************************************/
/*!
    @brief  Never reached: setup() ends with deep sleep. Arduino needs it to
            exist.
    @return Nothing
*/
/**************************************************************************/
void loop() {
  // Nothing here: everything happens in setup()
}

/**************************** WiFi functions ********************************/

/**************************************************************************/
/*!
    @brief  Turns WiFi on and connects to Adafruit IO. Gives up after
            WIFI_TIMEOUT_S: without that limit, a router that is off would keep
            the radio on until the battery is empty. Called by setup() when
            there is something to send.
    @return True if connected, false if it took too long
*/
/**************************************************************************/
bool connectIO() {
  Serial.print(F("Connecting to Adafruit IO"));
  io.connect();

  uint32_t start = millis();
  // Wait until we are connected
  while (io.status() < AIO_CONNECTED) {
    // Has it taken too long?
    if (millis() - start > WIFI_TIMEOUT_S * 1000UL) {
      Serial.print(F("\nGave up: "));
      Serial.println(io.statusText());
      return false;
    }
    Serial.print('.');
    delay(250);
  }
  Serial.println(F(" connected"));
  return true;
}

/**************************************************************************/
/*!
    @brief  Sends the latest readings to the seven feeds on Adafruit IO, and
            prints if it worked. Called by setup() after wing.read() and
            connectIO().
    @return Nothing
*/
/**************************************************************************/
void sendReading() {
  // The numbers after the value are latitude, longitude and height (not used),
  // and the last one is the number of decimals
  bool sent = feed_battery_v->save(wing.reading.battery_V, 0, 0, 0, 3);
  sent &= feed_battery_ma->save(wing.reading.battery_mA, 0, 0, 0, 1);
  sent &= feed_percent->save(wing.reading.percent, 0, 0, 0, 1);
  sent &= feed_solar_v->save(wing.reading.solar_V, 0, 0, 0, 2);
  sent &= feed_solar_ma->save(wing.reading.solar_mA, 0, 0, 0, 1);
  sent &= feed_load_v->save(wing.reading.load_V, 0, 0, 0, 2);
  sent &= feed_source->save(String(wing.sourceName()));

  io.run(500); // let the last message out before WiFi goes off
  Serial.println(sent ? F("Sent") : F("Could not send everything"));
}

/**************************************************************************/
/*!
    @brief  Turns the WiFi radio off, in the way that this board needs, so that
            it does not use power during the sleep. Called by setup() before
            deepSleep(), also when the connection failed.
    @return Nothing
*/
/**************************************************************************/
void wifiOff() {
// ESP32 boards, or one of the two WiFi chips for M0 and M4?
#if defined(ARDUINO_ARCH_ESP32)
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
#elif defined(USE_AIRLIFT) || defined(USE_WINC1500)
  WiFi.end();
#endif
// The AirLift needs one more step
#if defined(USE_AIRLIFT)
  // Hold the AirLift's own ESP32 in reset, or it stays awake while we sleep
  pinMode(AIRLIFT_RESET, OUTPUT);
  digitalWrite(AIRLIFT_RESET, LOW);
#endif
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
  // Move your servo here, for example:
  // servo.write(90);
  delay(500);
  wing.boosterOff();
}
#endif

/**************************************************************************/
/*!
    @brief  Prints the latest readings, and warns if the battery is charged too
            fast. Called by setup() after wing.read().
    @return Nothing
*/
/**************************************************************************/
void printReading() {
  // The compile-time check trusts what you typed. This one measures.
  // Is more current going in than the battery's datasheet allows?
  if (wing.reading.battery_mA > BATTERY_MAH * BATTERY_MAX_CHARGE_C) {
    Serial.println(F("WARNING: charging too fast for this battery! Unplug it"));
  }

  Serial.print(F("Battery "));
  Serial.print(wing.reading.battery_V, 3);
  Serial.print(F(" V, "));
  Serial.print(wing.reading.battery_mA, 1); // positive = charging
  Serial.print(F(" mA, "));
  Serial.print(wing.reading.percent, 1);
  Serial.println(wing.reading.percent_exact ? F(" %") : F(" % (about)"));

  Serial.print(F("Solar "));
  Serial.print(wing.reading.solar_V, 2);
  Serial.print(F(" V, "));
  Serial.print(wing.reading.solar_mA, 1);
  Serial.println(F(" mA"));

  Serial.print(F("LOAD "));
  Serial.print(wing.reading.load_V, 2);
  Serial.print(F(" V, running from "));
  Serial.println(wing.sourceName());
}
