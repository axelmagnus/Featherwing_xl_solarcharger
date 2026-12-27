/*!
 * @file 04_battery_tuning.ino
 *
 * Measures how much charge YOUR battery really holds, so that the state of
 * charge gets right, and how low it can go before WiFi and the Feather give up.
 * Drains a full battery once, and gives you:
 *   - the real BATTERY_MAH, for the other examples
 *   - the battery's voltage curve, for a better first guess with a new battery
 *   - a log of the whole test as CSV, for a spreadsheet
 *
 * Run it before examples 2 and 3, and type the result into them.
 *
 * ESP32 boards only (S2, S3, V2, HUZZAH32): it needs WiFi and flash storage.
 *
 * How to use it:
 *   1. Run 01_solar_test first. Copy config.example.h to config.h and fill it in.
 *   2. Upload this with the battery in the Wing's JST socket. Leave USB in until
 *      the NeoPixel blinks BLUE = full. This can take hours.
 *   3. Unplug USB and solar. The test starts by itself:
 *        a. WiFi on. Reports to Adafruit IO once a minute, and logs to flash.
 *           The NeoPixel flashes the battery's colour every 10 seconds.
 *        b. When the battery gets low, WiFi makes the Feather brown out and
 *           restart. After 5 brownouts in a row WiFi stays off. The NeoPixel is
 *           now steady RED, and the log goes to flash only.
 *        c. At CUT_OFF_VOLTAGE, or after 5 more brownouts in a row, the test is
 *           done. The NeoPixel goes off and the Feather sleeps. Once a minute it
 *           wakes up and blinks the small red LED for 3 seconds, 2 times a
 *           second. When the battery is too low for that, it stays dark.
 *      WiFi uses roughly 100 mA, so 1500 mAh can take 15 hours.
 *   4. Recharge the battery soon after!
 *
 * How to read the result: plug in USB and press RESET. When the red LED stays on,
 * the log is saved as battery.csv in the Feather's flash.
 *   - The result: open the Serial Monitor at 115200 baud.
 *   - The file: close the Serial Monitor, and open this page in Chrome or Edge:
 *     https://thelastoutpostworkshop.github.io/ESPConnect/
 *     Connect, open the file system (FATFS or LittleFS) and download battery.csv
 *   - Or copy the CSV lines from the Serial Monitor.
 * Letters to send in the Serial Monitor:
 *   p  print it again
 *   e  save battery.csv even if there are other files, may ERASE them
 *   n  new test (the old log is erased when that test starts)
 * The log stays in flash without power, and also if you upload a sketch again,
 * unless you turn on Tools -> Erase All Flash Before Sketch Upload.
 *
 * DANGER: below 3.0 V a LiPo is damaged, a little more for each time and the
 * lower it gets. After a really deep discharge it can be dangerous to charge.
 * Use a battery with a protection circuit, and don't leave it empty.
 *
 * Want it faster? Connect a 15 ohm, 5 W resistor between the Feather's BAT and
 * GND pins, about 250 mA more. It gets hot, and the sketch can NOT turn it off:
 * it goes on draining below the cut-off. Stay nearby, and disconnect it when the
 * NeoPixel turns red.
 *
 * Don't connect USB or solar during the test: they take over the load, and the
 * test has to start again.
 *
 * MIT license, all text here must be included in any redistribution.
 */

/************************** Configuration ***********************************/

// Is another kind of board chosen under Tools -> Board? Stop here.
#if !defined(ARDUINO_ARCH_ESP32)
#error "This example is for the ESP32 Feathers only"
#endif
// Is config.h missing? It holds your passwords, so it is not on GitHub.
#if !__has_include("config.h")
#error "Copy config.example.h to config.h and fill in your WiFi and IO key"
#endif
#include "config.h"

#define BATTERY_MAH 1500 // capacity printed on your battery

// SAFETY: look these two up before you connect a battery! Charging too fast can
// set a LiPo on fire. The code can't limit the current, only JP1 on the Wing can.
#define BATTERY_MAX_CHARGE_C 1.0 // "max charge current" in the battery's
                                 // datasheet. Can't find it? Use 0.5
#define JP1_CUT 0 // 0 = as built, charges at about 1 A. 1 = JP1 cut, about 0.5 A

// SAFETY: look this up too! It is called "discharge cut-off voltage" in the
// battery's datasheet, and the test stops there. Can't find it? 3.0 is the usual
// limit for a LiPo, and 3.2 is gentler. Lower than 3.0 does not compile.
#define CUT_OFF_VOLTAGE 3.00

#define EMPTY_VOLTS 3.20   // what the library calls empty, gives BATTERY_MAH
#define LOW_VOLTS 3.50     // low battery: log every minute from here, and take
                           // an unexplained restart for a brownout
#define MAX_BROWNOUTS 5    // this many in a row: go on without WiFi
#define SAMPLE_SECONDS 10  // time between measurements
#define SEND_EVERY 6       // every 6th measurement = report once a minute
#define BATTERY_OHMS 0.15  // inner resistance, to work out the resting voltage

/**************************** Libraries *************************************/

#include <AdafruitIO_WiFi.h>
#include <FFat.h>        // for battery.csv, on boards with a FATFS partition
#include <LittleFS.h>    // the same, on the other boards
#include <Preferences.h> // flash storage that survives losing power
#include <Solar_Featherwing.h>
#include <esp_partition.h>
#include <esp_sleep.h>
#include <esp_system.h> // for the reset reason

// The compiler only knows the numbers you typed above. It stops here if they
// don't match (10 % margin for the charger's tolerance)
static_assert(BATTERY_MAH * BATTERY_MAX_CHARGE_C >= (JP1_CUT ? 550 : 1100),
              "The Wing charges too fast for this battery! Cut JP1, see README");
static_assert(CUT_OFF_VOLTAGE >= 3.0, "Below 3.0 V the battery is damaged");

/************************** Adafruit IO client ******************************/

AdafruitIO_WiFi io(IO_USERNAME, IO_KEY, WIFI_SSID, WIFI_PASS);

// The first two are shared with example 3. Together the two examples use 10
// feeds, which is all you get in a free account.
AdafruitIO_Feed *feed_volts = io.feed("solar-battery-volts");
AdafruitIO_Feed *feed_ma = io.feed("solar-battery-ma");
AdafruitIO_Feed *feed_used = io.feed("tuning-used-mah");
AdafruitIO_Feed *feed_rest = io.feed("tuning-rest-volts");
AdafruitIO_Feed *feed_status = io.feed("tuning-status");

/******************************* The log ************************************/

// One line of the log, 12 bytes
typedef struct {
  uint16_t minute;    // since the start
  uint16_t mV;        // battery voltage
  uint16_t rest_mV;   // the same without the load
  int16_t mA;         // average since the last report, negative = draining
  uint16_t mAh;       // drained so far
  uint8_t wifi;       // 1 = on
  uint8_t brownouts;  // total so far
} row_t;

// The flash storage has 20 kB in all, so the log is written every few minutes
// (3 for 1500 mAh), and every minute when the battery is low.
#define LOG_MINUTES (BATTERY_MAH < 1000 ? 1 : BATTERY_MAH / 500)
#define MAX_ROWS 600
#define ROWS_PER_BLOCK 20 // saved in blocks, so only a little is rewritten
row_t rows[MAX_ROWS];
uint16_t row_count = 0;

/************************ Example Starts Here *******************************/

Solar_Featherwing wing;
Preferences flash;

// Where we are in the test
enum { WAIT_FULL, DRAINING, DONE };
uint8_t state = WAIT_FULL;

// Why the test ended
enum { END_NONE, END_VOLTAGE, END_BROWNOUT, END_POWER_LOST };

// The INA228 counts from this number and down. Twice the capacity, because a
// battery can hold more than it says, and the library stops counting at 0.
#define COUNT_FROM (2.0 * BATTERY_MAH)

// All of this is saved in flash. RTC memory would not do: its content can't be
// trusted after a brownout, and it is lost without power.
struct {
  float used_mAh;       // drained so far
  float rest_V;         // resting voltage, smoothed
  float empty_mAh;      // drained when it passed EMPTY_VOLTS, 0 = not yet
  float brownout_mAh;   // drained at the first brownout, 0 = none yet
  float brownout_V;     // resting voltage at the first brownout
  uint16_t minutes;     // length of the test
  uint8_t in_a_row;     // brownouts since things last worked
  uint8_t brownouts;    // all of them
  uint8_t offline;      // 1 = too low for WiFi, log to flash only
  uint8_t why;          // why it ended
  uint8_t cleared;      // 1 = our count is removed from the INA228
} test;

float used_at_report = 0;
uint32_t last_report_ms = 0;
uint8_t samples = 0; // since the last report
bool full = false;   // seen full, ready to start

/**************************************************************************/
/*!
    @brief  Runs once after every start. That is not only at power-up: also
            after a brownout, after RESET, and each time the Feather wakes from
            deep sleep.

            It reads from flash how far the test had come, and carries on from
            there. A new test starts with waiting for a full battery.
    @return Nothing
*/
/**************************************************************************/
void setup() {
  esp_reset_reason_t reason = esp_reset_reason();
  pinMode(LED_BUILTIN, OUTPUT);

  flash.begin("tuning");
  state = flash.getUChar("state", WAIT_FULL);
  // Is there a saved test, of the same size as our struct? A different size
  // means that it comes from another version of this sketch, so skip it.
  if (flash.getBytesLength("test") == sizeof(test)) {
    flash.getBytes("test", &test, sizeof(test));
  }
  // First of all, before anything that uses power: if the next lines cause a
  // brownout, this one has already been counted
  countBrownout(reason);
  // Is a test running, with WiFi given up? Show it at once.
  if (state == DRAINING && test.offline) {
    wing.setPixel(0xFF0000); // steady red: battery very low
  }

  Serial.begin(115200);
  delay(500);

  wing.settings.battery_mAh = COUNT_FROM;
  wing.settings.battery_ohms = BATTERY_OHMS;
  wing.settings.use_booster = false;
  // Keep the library from correcting the count: that is what we want to measure
  wing.settings.full_volts = 9;
  wing.settings.empty_volts = 0;

  // Does the battery monitor not answer, or not give a reading? Try again from
  // the start in 10 seconds.
  if (!wing.begin() || !wing.read()) {
    Serial.println(F("No INA228. Is a battery connected to the Wing?"));
    delay(10000);
    ESP.restart();
  }

  loadRows();
  // Is the test already done? Then show the result.
  if (state == DONE) {
    showResult(); // does not return, unless you ask for a new test
  } else if (state == DRAINING) {
    // Or did we restart in the middle of a test? Carry on with it.
    resumeTest();
  }

  Serial.println(F("\nSolar Featherwing battery tuning"));
  // May we use WiFi? Yes while the battery can take it, and always while we
  // wait for a new test to start.
  if (!test.offline || state == WAIT_FULL) {
    // WiFi stays on all the time: it is our load, too. If it does not connect
    // the test still works, and the log is in flash.
    io.connect();
    WiFi.setSleep(false); // no power saving, we WANT to use current
  }

  // Is no test running yet? Tell the user what to do.
  if (state == WAIT_FULL) {
    Serial.println(F("Waiting for a full battery. Leave USB connected."));
    Serial.println(F("Send f if you know that it is full, p for the last log."));
  }
}

/**************************************************************************/
/*!
    @brief  Runs over and over after setup(). Only passes the work on to
            waitForFull() before the test, and to drain() during it. When the
            test is done we never get here, because setup() goes to showResult()
            instead.
    @return Nothing
*/
/**************************************************************************/
void loop() {
  // Are we still waiting for a full battery?
  if (state == WAIT_FULL) {
    keepOnline();
    waitForFull();
  } else {
    // No, so the test is running
    // Is WiFi still in use?
    if (!test.offline) {
      keepOnline();
    }
    drain();
  }
}

/**************************** 1. Wait for full ******************************/

/**************************************************************************/
/*!
    @brief  Step 1: waits for the battery to be full, and then for you to unplug
            USB and solar. Takes one reading per call, about once a second, and
            starts the test when both are true.

            The NeoPixel blinks yellow for "connect USB" and blue for "full,
            unplug USB". Called from loop() until the test starts.
    @return Nothing
*/
/**************************************************************************/
void waitForFull() {
  static uint8_t full_count = 0;
  static bool you_said_so = false; // f was sent
  static uint32_t last_print = 0;

  delay(1000);
  // Did the battery monitor not answer? Try again next time.
  if (!wing.read()) {
    return;
  }
  bool source = wing.sourcePresent();

  // Is more current going in than the battery's datasheet allows? The check
  // when compiling trusts what you typed, this one measures.
  if (wing.reading.battery_mA > BATTERY_MAH * BATTERY_MAX_CHARGE_C) {
    Serial.println(F("WARNING: charging too fast for this battery! Unplug it"));
  }

  int key = Serial.read();
  // Did you send f, "the battery is full"?
  if (key == 'f') {
    you_said_so = true;
  } else {
    // Any other letter, or -1 for none
    checkKey(key);
  }

  // Full = high voltage, and the charger has stopped. Five times in a row, so
  // that a single odd reading does not count.
  if (source && wing.reading.battery_V > 4.10 &&
      fabsf(wing.reading.battery_mA) < 20) {
    // Not yet five in a row? Count this one.
    if (full_count < 5) {
      full_count++;
    }
  } else if (source) {
    // USB or solar is connected, but the battery is not full
    full_count = 0;
    full = you_said_so; // it has started to charge again
  }
  // Seen full five times in a row, or did you say so?
  if (full_count >= 5 || you_said_so) {
    // Is this the first time? Then say it, but only once.
    if (!full) {
      Serial.println(F("FULL. Unplug USB and solar to start the test."));
    }
    full = true;
  }

  // Full, and USB and solar unplugged? Now the battery is alone, so start.
  if (full && !source) {
    startTest();
    return;
  }

  // Full, but something is still connected? Blink blue.
  if (full) {
    blink(0x0000FF, 1);
  } else if (!source) {
    // Not full, and nothing is charging it
    blink(0xFFB000, 1); // yellow: not full yet, connect USB
  }

  // More than 10 seconds since the last line in the Serial Monitor?
  if (millis() - last_print > 10000) {
    last_print = millis();
    Serial.printf("%.3f V  %.0f mA (%.2f C)  from ", wing.reading.battery_V,
                  wing.reading.battery_mA,
                  wing.reading.battery_mA / BATTERY_MAH);
    Serial.println(wing.sourceName());
  }
}

/**************************************************************************/
/*!
    @brief  Starts a new test: erases the old log, sets the INA228's counter to
            the starting value and saves the first line of the log. The state is
            saved last, so if the power is lost halfway we just wait for a full
            battery again.

            Called once by waitForFull(), when the battery is full and on its
            own.
    @return Nothing
*/
/**************************************************************************/
void startTest() {
  uint8_t ours = flash.getUChar("ours", 0);
  flash.clear(); // the old log
  flash.putUChar("ours", ours);
  memset(&test, 0, sizeof(test));
  row_count = 0;

  wing.setCharge_mAh(COUNT_FROM); // the counter starts here
  test.rest_V = restingVolts();
  used_at_report = 0;
  samples = 0;
  last_report_ms = millis();

  addRow(wing.reading.battery_mA);
  saveTest();
  state = DRAINING;
  flash.putUChar("state", state);
  sendStatus("started");
}

/******************************* 2. Drain ***********************************/

/**************************************************************************/
/*!
    @brief  Step 2: the test itself. Measures every SAMPLE_SECONDS while WiFi
            drains the battery, shows the status on the NeoPixel, and calls
            report() once a minute.

            Ends the test when the battery reaches CUT_OFF_VOLTAGE, and cancels
            it if USB or solar is connected. Called from loop() all the time,
            and returns at once when it is not yet time to measure.
    @return Nothing
*/
/**************************************************************************/
void drain() {
  static uint8_t end_count = 0;
  static uint8_t empty_count = 0;
  static uint8_t source_count = 0;
  static uint32_t last_sample = 0;

  // Is it too early for the next measurement?
  if (millis() - last_sample < SAMPLE_SECONDS * 1000UL) {
    delay(10);
    return;
  }
  last_sample = millis();
  // Did the battery monitor not answer? Skip this measurement.
  if (!wing.read()) {
    return;
  }

  // USB or solar connected? Then the battery is not alone any more.
  source_count = wing.sourcePresent() ? source_count + 1 : 0;
  // Three measurements in a row with USB or solar? Cancel the test. One alone
  // could be a bad reading.
  if (source_count >= 3) {
    // The log is kept until the next test starts
    sendStatus("stopped: USB or solar connected");
    flash.putUChar("state", WAIT_FULL);
    wing.setCharge_mAh(BATTERY_MAH - test.used_mAh, false); // a real value again
    saveCsv();
    delay(1000);
    ESP.restart();
  }

  test.used_mAh = COUNT_FROM - wing.getCharge_mAh();
  test.rest_V += (restingVolts() - test.rest_V) * 0.2; // smooth out WiFi peaks

  // Is WiFi given up? Steady red. begin() and others may have turned it off.
  if (test.offline) {
    wing.setPixel(0xFF0000);
  } else {
    // Still with WiFi: flash the battery's colour
    wing.showStatus();
  }

  // Three in a row, so that a WiFi peak does not count
  float volts = wing.reading.battery_V;
  empty_count = volts <= EMPTY_VOLTS ? empty_count + 1 : 0;
  // Three in a row at EMPTY_VOLTS or lower, for the first time? Save how much
  // has been drained: this becomes BATTERY_MAH. The test goes on.
  if (empty_count >= 3 && test.empty_mAh == 0) {
    test.empty_mAh = test.used_mAh;
    saveTest();
    sendStatus("3.20 V: empty for the other examples, going on");
  }
  end_count = volts <= CUT_OFF_VOLTAGE ? end_count + 1 : 0;
  // Three in a row at the cut-off voltage or lower? The test is done.
  if (end_count >= 3) {
    finish(END_VOLTAGE);
  }

  // Enough measurements for a report? Six of them = one minute.
  if (++samples >= SEND_EVERY) {
    samples = 0;
    report();
  }
}

/**************************************************************************/
/*!
    @brief  Runs once a minute during the test. Works out the average current
            since the last report, saves the progress and the log in flash,
            prints a line, and sends the values to Adafruit IO if WiFi is still
            in use.

            It also resets the count of brownouts in a row, because a whole
            minute without one means that things work again. Called by drain().
    @return Nothing
*/
/**************************************************************************/
void report() {
  // The INA228 counted all the time, so this average includes every WiFi peak
  float hours = (millis() - last_report_ms) / 3600000.0;
  float average_mA = -(test.used_mAh - used_at_report) / hours;
  last_report_ms = millis();
  used_at_report = test.used_mAh;
  test.minutes += SEND_EVERY * SAMPLE_SECONDS / 60;

  // Flash first: sending can cause a brownout
  // Is it time for a new line in the log? Every LOG_MINUTES, and every minute
  // when the battery is low, because the voltage falls fast at the end.
  if (test.minutes % LOG_MINUTES == 0 ||
      wing.reading.battery_V < LOW_VOLTS) {
    addRow(average_mA);
  }
  saveTest();

  Serial.printf("%u min  %.3f V (rest %.3f V)  %.1f mA (%.2f C)  %.1f mAh\n",
                test.minutes, wing.reading.battery_V, test.rest_V, average_mA,
                average_mA / BATTERY_MAH, test.used_mAh);

  // Is WiFi given up? Then we are finished here.
  if (test.offline) {
    test.in_a_row = 0; // a whole minute without a brownout
    saveTest();
    return;
  }
  // No contact with Adafruit IO right now? The log in flash has it all.
  if (io.status() != AIO_CONNECTED) {
    Serial.println(F("Adafruit IO is not connected. The test goes on anyway."));
    return;
  }
  // The numbers after the value are latitude, longitude and height (not used),
  // and the last one is the number of decimals
  feed_volts->save(wing.reading.battery_V, 0, 0, 0, 3);
  feed_ma->save(average_mA, 0, 0, 0, 1);
  feed_used->save(test.used_mAh, 0, 0, 0, 1);
  feed_rest->save(test.rest_V, 0, 0, 0, 3);

  // Were there brownouts just before this?
  if (test.in_a_row > 0) {
    // WiFi worked for a whole minute, so start counting again
    char text[40];
    snprintf(text, sizeof(text), "back after %u brownouts", test.in_a_row);
    sendStatus(text);
    test.in_a_row = 0;
    saveTest();
  }
}

/**************************************************************************/
/*!
    @brief  Finds out if the Feather has just restarted because of a brownout,
            and counts it. A brownout is when the voltage drops so low that the
            ESP32 resets itself, often when WiFi turns on.

            After MAX_BROWNOUTS in a row, WiFi is turned off for the rest of the
            test. After as many again without WiFi, the test is done.

            Called first of all in setup(). It must come before anything that
            uses power: with a very weak battery we might never get further, and
            then nothing would be counted and the Feather would restart forever.
            It uses the values that were saved in flash.
    @param  reason Why the ESP32 started, from esp_reset_reason()
    @return Nothing. The result is in `test` and `state`. Does not return at all
            if the test is done and the battery is too weak to stay awake
*/
/**************************************************************************/
void countBrownout(esp_reset_reason_t reason) {
  bool brownout = reason == ESP_RST_BROWNOUT;

  // Is the test done, and is the battery too weak even to wake up?
  if (state == DONE && brownout) {
    // Too weak even to blink the LED: straight back to sleep for an hour
    esp_sleep_enable_timer_wakeup(3600 * 1000000ULL);
    esp_deep_sleep_start();
  }
  // Did it start from "power on", and was the battery low in the last saved
  // measurement? Then this was probably a brownout too. If the voltage drops far
  // enough, the ESP32 loses all power, forgets that it was a brownout, and says
  // "power on" when it comes back. The voltage is how we tell the difference:
  //   below LOW_VOLTS   the battery is nearly empty, so a brownout is likely
  //   above LOW_VOLTS   a healthy battery does not brown out. Somebody pressed
  //                     RESET or unplugged the battery, so don't count it.
  // RESET also says "power on", so don't press it when the battery is low.
  if (reason == ESP_RST_POWERON && test.rest_V < LOW_VOLTS) {
    brownout = true;
  }
  // No test running, or not a brownout? Then there is nothing to count.
  if (state != DRAINING || !brownout) {
    return;
  }

  test.in_a_row++;
  // Room for one more? The total is one byte, which would start again at 0.
  if (test.brownouts < 255) {
    test.brownouts++;
  }
  // Is this the first brownout in the test? Remember when it happened.
  if (test.brownout_mAh == 0) {
    test.brownout_mAh = test.used_mAh; // up to a minute old
    test.brownout_V = test.rest_V;
  }
  // Too many in a row? Turn off WiFi, or end the test if it is off already.
  if (test.in_a_row >= MAX_BROWNOUTS) {
    test.in_a_row = 0;
    // Was WiFi already off?
    if (test.offline) {
      // Even without WiFi it can't run any more
      test.why = END_BROWNOUT;
      state = DONE;
      flash.putUChar("state", state);
    }
    test.offline = 1; // from now on without WiFi
  }
  saveTest();
}

/**************************************************************************/
/*!
    @brief  Carries on with a test after a restart. The INA228 runs straight
            from the battery and kept counting while the Feather was down, so
            nothing is lost.

            Called by setup() when the saved state is DRAINING. Goes on to
            finish(), and never returns, if the battery has lost contact or is
            already at the cut-off voltage.
    @return Nothing
*/
/**************************************************************************/
void resumeTest() {
  // Has the INA228 forgotten that its count is exact?
  if (!wing.reading.percent_exact) {
    // The INA228 has lost its count, so it lost power: the battery was unplugged
    // or its protection circuit switched it off. Use the last saved value.
    finish(END_POWER_LOST);
  }
  test.used_mAh = COUNT_FROM - wing.getCharge_mAh();
  used_at_report = test.used_mAh;
  last_report_ms = millis();

  // Was it a brownout, or is WiFi given up? Then add a line to the log at once,
  // because we may not last until the next one.
  if (test.in_a_row > 0 || test.offline) {
    addRow(wing.reading.battery_mA);
    saveTest();
  }
  // Is WiFi given up? Then show steady red.
  if (test.offline) {
    wing.setPixel(0xFF0000); // begin() turned it off
  }
  Serial.printf("Restarted during the test, brownouts: %u\n", test.brownouts);

  // Already too low? Don't wait for three samples after every restart.
  if (wing.reading.battery_V <= CUT_OFF_VOLTAGE) {
    finish(END_VOLTAGE);
  }
}

/******************************** 3. Done ***********************************/

/**************************************************************************/
/*!
    @brief  Step 3: ends the test. Saves the result in flash, sends a last
            message to Adafruit IO, turns WiFi off, blinks the red LED for 10
            seconds and goes to deep sleep.

            Called by drain() at the cut-off voltage, and by resumeTest() when
            the battery has lost contact or is already too low.
    @param  why The reason, one of the END_... values
    @return Does not return. After the sleep the Feather starts again from
            setup(), which then calls showResult()
*/
/**************************************************************************/
void finish(uint8_t why) {
  // Flash first. Everything after this may cause a brownout.
  test.why = why;
  // Can we trust the last measurement? Not if the battery was disconnected.
  if (why != END_POWER_LOST) {
    addRow(wing.reading.battery_mA);
  }
  saveTest();
  flash.putUChar("state", DONE);

  // A normal end, with WiFi still in use? Then send the news.
  if (why == END_VOLTAGE && !test.offline) {
    char text[40];
    snprintf(text, sizeof(text), "done: %.0f mAh", test.used_mAh);
    sendStatus(text);
    // Is it connected?
    if (io.status() == AIO_CONNECTED) {
      io.run(500); // let the message out
    }
  }
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);

  clearCount();
  wing.setPixel(0);
  blinkLed(20);
  wing.deepSleep(60, SOLARWING_SLEEP_LOWEST);
}

/**************************************************************************/
/*!
    @brief  Sets the charge in the INA228 to 0 mAh, once after each test. During
            the test the counter holds our own number, which is not a real state
            of charge. Without this, the other examples would show 100 % on an
            empty battery.

            Called by finish(), and by showResult() in case finish() was never
            reached.
    @return Nothing
*/
/**************************************************************************/
void clearCount() {
  // Not done yet? Only once, or we would erase what is charged afterwards.
  if (!test.cleared) {
    wing.setCharge_mAh(0);
    test.cleared = 1;
    saveTest();
  }
}

/**************************************************************************/
/*!
    @brief  Runs after every start when the test is done.

            On battery: blinks the red LED and goes back to deep sleep, so it
            does not return.

            With USB or solar: saves battery.csv, turns the red LED on, and
            prints the log and the result when the Serial Monitor opens. Then
            waits for letters from you.

            Called by setup() when the saved state is DONE.
    @return Nothing, and only when you send n for a new test
*/
/**************************************************************************/
void showResult() {
  clearCount();

  // On battery: blink the red LED and go back to sleep. Blinking all the time
  // would drain the battery even more. When it is too low, stay dark.
  // Are we running on the battery?
  if (!wing.sourcePresent()) {
    bool too_low = wing.reading.battery_V < CUT_OFF_VOLTAGE;
    // Is there enough left to blink?
    if (!too_low) {
      blinkLed(6);
    }
    wing.deepSleep(too_low ? 3600 : 60, SOLARWING_SLEEP_LOWEST);
  }

  // USB is connected, so now it is safe to write a file. LED on = file saved
  digitalWrite(LED_BUILTIN, saveCsv());

  // Print everything as soon as the Serial Monitor is open
  bool was_open = false;
  while (true) {
    bool open = Serial;
    int key = Serial.read();
    // Did you send n? Leave the loop, for a new test.
    if (key == 'n') {
      break;
    }
    // Was the Serial Monitor opened just now? Do the same as for the letter p.
    if (open && !was_open) {
      delay(500);
      key = 'p';
    }
    checkKey(key);
    was_open = open;

    delay(200);
    // USB unplugged? Restart, which goes back to sleep
    if (wing.read() && !wing.sourcePresent()) {
      ESP.restart();
    }
  }
  digitalWrite(LED_BUILTIN, LOW);
  state = WAIT_FULL;
  flash.putUChar("state", state);
}

/**************************************************************************/
/*!
    @brief  Handles the letters that work both before and after a test: p prints
            everything again, and e saves battery.csv even if there are other
            files in the flash. Called by waitForFull() and showResult().
    @param  key The letter from the Serial Monitor, or -1 for none
    @return Nothing
*/
/**************************************************************************/
void checkKey(int key) {
  // p = print again?
  if (key == 'p') {
    printLog();
    printResult();
    saveCsv();
  } else if (key == 'e') {
    // e = save the file even if it erases others
    flash.putUChar("ours", 1); // you said that we may use it
    digitalWrite(LED_BUILTIN, saveCsv());
  }
}

/**************************************************************************/
/*!
    @brief  Prints the whole log in the Serial Monitor as CSV, between two
            marker lines. Copy what is between them into a file that ends with
            .csv, and open it as a spreadsheet. Called by checkKey().
    @return Nothing
*/
/**************************************************************************/
void printLog() {
  Serial.println(F("\n----- CSV starts on the next line -----"));
  writeCsv(Serial);
  Serial.println(F("----- CSV ended on the line above -----"));
}

/**************************************************************************/
/*!
    @brief  Writes the log as CSV text: one line with the column names, and then
            one line per measurement. Used both for the Serial Monitor and for
            the file, so they are always the same. Called by printLog() and
            saveCsv().
    @param  out Where to write: Serial, or an open file
    @return Nothing
*/
/**************************************************************************/
void writeCsv(Print &out) {
  out.println(F("minute,battery_V,rest_V,mA,mAh,wifi,brownouts"));
  for (uint16_t i = 0; i < row_count; i++) {
    const row_t &r = rows[i];
    out.printf("%u,%.3f,%.3f,%d,%u,%u,%u\n", r.minute, r.mV / 1000.0,
               r.rest_mV / 1000.0, r.mA, r.mAh, r.wifi, r.brownouts);
  }
}

/**************************************************************************/
/*!
    @brief  Prints the result of the last test: how much was drained, when WiFi
            gave up, why the test ended, and the lines to copy into the other
            examples. Called by checkKey().
    @return Nothing
*/
/**************************************************************************/
void printResult() {
  // Is the log empty?
  if (row_count == 0) {
    Serial.println(F("No test in flash yet"));
    return;
  }

  Serial.println(F("\n************ Battery tuning result ************"));
  Serial.printf("Drained %.0f mAh in %u minutes, the battery says %d mAh\n",
                test.used_mAh, test.minutes, BATTERY_MAH);
  // Was there any brownout?
  if (test.brownout_mAh > 0) {
    Serial.printf("First brownout:  %.0f mAh, resting voltage %.2f V\n",
                  test.brownout_mAh, test.brownout_V);
    Serial.printf("Brownouts:       %u, WiFi %s\n", test.brownouts,
                  test.offline ? "had to be turned off" : "recovered");
  }
  // Why did it end? At the cut-off voltage, as it should?
  if (test.why == END_VOLTAGE) {
    Serial.printf("Ended at %.2f V, as planned\n", (double)CUT_OFF_VOLTAGE);
  } else if (test.why == END_BROWNOUT) {
    // Or because it kept restarting even without WiFi?
    Serial.println(F("Ended by brownouts, even without WiFi"));
  } else if (test.why == END_POWER_LOST) {
    // Or because the INA228 lost its power?
    Serial.println(F("The battery lost contact, or its protection circuit"));
    Serial.println(F("switched off. Up to a minute is missing. If you unplugged"));
    Serial.println(F("it, the result is wrong: test again."));
  } else {
    // None of them: it was cancelled
    Serial.println(F("NOT FINISHED, so there is no capacity to use"));
    return;
  }

  // The library calls 3.20 V empty, so that is where its 0 % should be
  Serial.println(F("\nPut this in the other examples:"));
  Serial.printf("#define BATTERY_MAH %.0f\n", capacity());

  // Enough lines in the log to draw a voltage curve?
  if (row_count >= 20) {
    Serial.println(F("\nAnd, if you like, this in Solar_Featherwing.cpp:"));
    Serial.print(F("} lipo_curve[] = {"));
    for (int percent = 100; percent >= 0; percent -= 5) {
      Serial.printf("{%.2f, %d}%s", curveVolts(percent), percent,
                    percent ? ", " : "};\n");
    }
  }
  Serial.println(F("\nSend p to print again, n to start a new test"));
}

/**************************************************************************/
/*!
    @brief  Works out the capacity to use in the other examples. They call
            EMPTY_VOLTS empty, so only the charge down to there counts. Called
            by printResult() and curveVolts().
    @return mAh drained down to EMPTY_VOLTS, or to the end of the test if it
            never got that low
*/
/**************************************************************************/
float capacity() {
  return test.empty_mAh > 0 ? test.empty_mAh : test.used_mAh;
}

/**************************************************************************/
/*!
    @brief  Finds the resting voltage at a certain state of charge. Looks for
            the two log lines on each side of it, and works out the value
            between them. Used by printResult() for the voltage curve.
    @param  percent State of charge, 0 to 100
    @return Volts without load
*/
/**************************************************************************/
float curveVolts(int percent) {
  float used = capacity() * (100 - percent) / 100.0;
  for (uint16_t i = 1; i < row_count; i++) {
    // Is this the first line that has drained at least that much? Then the
    // answer is between this line and the one before.
    if (rows[i].mAh >= used) {
      float step = rows[i].mAh - rows[i - 1].mAh;
      float part = step > 0 ? (used - rows[i - 1].mAh) / step : 0;
      return (rows[i - 1].rest_mV +
              part * (rows[i].rest_mV - rows[i - 1].rest_mV)) /
             1000.0;
    }
  }
  return rows[row_count - 1].rest_mV / 1000.0;
}

/***************************** Flash storage ********************************/

/**************************************************************************/
/*!
    @brief  Saves the `test` struct in flash, so that it survives a brownout or
            a flat battery. Called every time something important in it has
            changed.
    @return Nothing
*/
/**************************************************************************/
void saveTest() { flash.putBytes("test", &test, sizeof(test)); }

/**************************************************************************/
/*!
    @brief  Adds one line to the log, in RAM and in flash. Does nothing when the
            log is full. The lines are saved in blocks of ROWS_PER_BLOCK, so
            that only a small part is written each time.

            Called by startTest(), report(), resumeTest() and finish().
    @param  mA Battery current to put in the line, negative = draining
    @return Nothing
*/
/**************************************************************************/
void addRow(float mA) {
  // Is the log full?
  if (row_count >= MAX_ROWS) {
    return;
  }
  row_t &r = rows[row_count];
  r.minute = test.minutes;
  r.mV = wing.reading.battery_V * 1000;
  r.rest_mV = test.rest_V * 1000;
  r.mA = mA;
  r.mAh = test.used_mAh > 0 ? test.used_mAh : 0;
  r.wifi = !test.offline;
  r.brownouts = test.brownouts;

  // Save the block that this line is in: log0, log1, log2...
  uint16_t block = row_count / ROWS_PER_BLOCK;
  uint16_t first = block * ROWS_PER_BLOCK;
  row_count++;
  char key[8];
  snprintf(key, sizeof(key), "log%u", block);
  size_t size = (row_count - first) * sizeof(row_t);
  // Was less saved than we asked for? Then something went wrong.
  if (flash.putBytes(key, &rows[first], size) != size) {
    Serial.println(F("Could not save the log, is the flash storage full?"));
  }
}

/**************************************************************************/
/*!
    @brief  Reads the log back from flash into RAM, block by block. Called by
            setup() after every start, because RAM is lost in deep sleep and
            brownouts.
    @return Nothing
*/
/**************************************************************************/
void loadRows() {
  row_count = 0;
  for (uint16_t block = 0; block < MAX_ROWS / ROWS_PER_BLOCK; block++) {
    char key[8];
    snprintf(key, sizeof(key), "log%u", block);
    // Is there no such block? Then we have read them all.
    if (!flash.isKey(key)) {
      break;
    }
    size_t size = flash.getBytes(key, &rows[row_count],
                                 ROWS_PER_BLOCK * sizeof(row_t));
    row_count += size / sizeof(row_t);
  }
}

/**************************************************************************/
/*!
    @brief  Saves the log as the file battery.csv in the Feather's flash, where
            ESPConnect can download it. If other files are in the way, it does
            nothing except asking you to send e.

            Only used with USB or solar connected: a brownout in the middle of
            this could ruin the file system. Called by showResult(), checkKey()
            and drain().
    @return True if the file was saved
*/
/**************************************************************************/
bool saveCsv() {
  // Is there nothing to save?
  if (row_count == 0) {
    return false;
  }
  // Tools -> Partition Scheme decides which kind of file storage there is
  const esp_partition_t *part = esp_partition_find_first(
      ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, NULL);
  bool fat = part != NULL;
  // No FATFS partition? Look for the other kind, which holds LittleFS.
  if (!fat) {
    part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                    ESP_PARTITION_SUBTYPE_DATA_SPIFFS, NULL);
  }
  // None of them either?
  if (part == NULL) {
    Serial.println(F("No battery.csv: this partition scheme has no file storage"));
    return false;
  }
  // Something else there, like your CircuitPython files? Ask first.
  if (!flash.getUChar("ours", 0) && !isBlank(part)) {
    Serial.println(F("No battery.csv: there are other files in the flash. Send e"));
    Serial.println(F("to save it anyway, but that may ERASE THE OTHER FILES."));
    return false;
  }
  flash.putUChar("ours", 1);

  // true = format it if needed, which takes a few seconds the first time
  bool ok = fat ? FFat.begin(true) : LittleFS.begin(true);
  // Did the file system start?
  if (ok) {
    File file = fat ? FFat.open("/battery.csv", FILE_WRITE)
                    : LittleFS.open("/battery.csv", FILE_WRITE);
    ok = file;
    // Did the file open?
    if (ok) {
      writeCsv(file);
      ok = file.getWriteError() == 0;
      file.close();
    }
    fat ? FFat.end() : LittleFS.end();
  }
  // Did everything work?
  if (ok) {
    Serial.printf("Saved as battery.csv (%s), get it with ESPConnect\n",
                  fat ? "FATFS" : "LittleFS");
  } else {
    Serial.println(F("Could not save battery.csv, copy the lines instead"));
  }
  return ok;
}

/**************************************************************************/
/*!
    @brief  Checks if a part of the flash has never been used. Flash that is
            erased is all ones, so any other value means that something is
            stored there. Used by saveCsv(), so that it does not erase your
            files without asking.
    @param  part The partition to look at
    @return True if it is empty, false if it holds something or can't be read
*/
/**************************************************************************/
bool isBlank(const esp_partition_t *part) {
  static uint32_t data[256];
  for (size_t at = 0; at < part->size; at += sizeof(data)) {
    // Can't it be read? Then be careful and say that it is in use.
    if (esp_partition_read(part, at, data, sizeof(data)) != ESP_OK) {
      return false;
    }
    for (uint32_t word : data) {
      // Is any bit not a one?
      if (word != 0xFFFFFFFF) {
        return false;
      }
    }
  }
  return true;
}

/**************************** Helper functions ******************************/

/**************************************************************************/
/*!
    @brief  Keeps the connection to Adafruit IO alive, and reconnects if it was
            lost. Called from loop() all the time while WiFi is in use.
    @return Nothing
*/
/**************************************************************************/
void keepOnline() {
  // Connected? Asking for status() also reconnects when that is needed.
  if (io.status() == AIO_CONNECTED) {
    io.run(0, true);
  }
}

/**************************************************************************/
/*!
    @brief  Prints a message in the Serial Monitor, and sends it to the feed
            tuning-status on Adafruit IO if we are connected. Used when
            something happens in the test: started, stopped, done and so on.
    @param  text The message
    @return Nothing
*/
/**************************************************************************/
void sendStatus(const char *text) {
  Serial.println(text);
  // Is WiFi still in use, and are we connected?
  if (!test.offline && io.status() == AIO_CONNECTED) {
    feed_status->save(text);
  }
}

/**************************************************************************/
/*!
    @brief  Estimates the voltage that the battery would have without a load. A
            battery's voltage sags when current is drawn, by current x inner
            resistance, so we add that back. Uses the latest wing.read(). Called
            by startTest() and drain().
    @return Volts
*/
/**************************************************************************/
float restingVolts() {
  return wing.reading.battery_V -
         wing.reading.battery_mA / 1000.0 * BATTERY_OHMS;
}

/**************************************************************************/
/*!
    @brief  Blinks the NeoPixel, 0.4 seconds per blink. Waits until it is ready.
            Used by waitForFull(). Nothing is seen on the HUZZAH32, which has no
            NeoPixel.
    @param  color 0xRRGGBB
    @param  times Number of blinks
    @return Nothing
*/
/**************************************************************************/
void blink(uint32_t color, uint8_t times) {
  for (uint8_t i = 0; i < times; i++) {
    wing.setPixel(color);
    delay(100);
    wing.setPixel(0);
    delay(300);
  }
}

/**************************************************************************/
/*!
    @brief  Blinks the small red LED on the Feather, 2 times a second. Waits
            until it is ready, and leaves the LED off. Used by finish() and
            showResult() to say that the test is done.
    @param  times Number of blinks
    @return Nothing
*/
/**************************************************************************/
void blinkLed(uint8_t times) {
  for (uint8_t i = 0; i < times; i++) {
    digitalWrite(LED_BUILTIN, HIGH);
    delay(250);
    digitalWrite(LED_BUILTIN, LOW);
    delay(250);
  }
}
