/*!
 * @file 01_solar_test.ino
 *
 * Start here. Tests everything on the Solar Featherwing, step by step, and then
 * prints all readings every 2 seconds. No sleeping and no WiFi in this one.
 *
 * Works on: Feather ESP32-S2 and S3 (plain, TFT, Reverse TFT), ESP32 V2,
 * HUZZAH32, M0 and M4. Pick yours under Tools -> Board.
 *
 * DANGER: the battery goes in the Wing's JST socket, never in the Feather's.
 *
 * Open the Serial Monitor at 115200 baud, and send one of these letters:
 *   b  booster on / off (if you have one connected)
 *   l  show all NeoPixel colours
 *   f  the battery is full: set the state of charge to 100 %
 *
 * MIT license, all text here must be included in any redistribution.
 */
#include <Solar_Featherwing.h>

/************************ Change these to suit you **************************/

#define BATTERY_MAH 1500 // capacity printed on your battery

// SAFETY: look these two up before you connect a battery! Charging too fast can
// set a LiPo on fire. The code can't limit the current, only JP1 on the Wing can.
#define BATTERY_MAX_CHARGE_C 1.0 // "max charge current" in the battery's
                                 // datasheet. Can't find it? Use 0.5
#define JP1_CUT 0 // 0 = as built, charges at about 1 A. 1 = JP1 cut, about 0.5 A

// The compiler only knows the numbers you typed above. It stops here if they
// don't match (10 % margin for the charger's tolerance)
static_assert(BATTERY_MAH *BATTERY_MAX_CHARGE_C >= (JP1_CUT ? 550 : 1100),
              "The Wing charges too fast for this battery! Cut JP1, see README");

#define PRINT_EVERY_MS 2000 // time between readings

/************************ Example Starts Here *******************************/

Solar_Featherwing wing;
bool booster = false;

/**************************************************************************/
/*!
    @brief  Runs once at power-up or RESET. Prints which board this is, checks
            the I2C pull-ups, looks for the two monitors, and lists everything
            on the I2C bus. If something is missing it says so, but goes on
            anyway.
    @return Nothing
*/
/**************************************************************************/
void setup() {
  Serial.begin(115200);
  // Wait for the Serial Monitor, but not forever: without a computer the
  // sketch should run too
  while (!Serial && millis() < 5000) {
    delay(10);
  }

  Serial.println(F("\nSolar Featherwing test"));
  Serial.print(F("Board:         "));
  Serial.println(F(SOLARWING_BOARD_NAME));
  Serial.print(F("Booster pin:   "));
  Serial.println(SOLARWING_BOOSTER_PIN);
  Serial.print(F("NeoPixel:      "));
  Serial.println(SOLARWING_HAS_NEOPIXEL ? F("yes") : F("none on this board"));

  // --- 1. I2C pull-ups. Has to be checked before begin() ---
  // ESP32 V2, HUZZAH32, M0 and M4 have none of their own
  Serial.print(F("I2C pull-ups:  "));
  // Are both I2C pins pulled up?
  if (Solar_Featherwing::pullupsFound()) {
    Serial.println(F("found"));
  } else {
    Serial.println(F("MISSING!"));
    Serial.println(F("  Fit R13 and R14 (4.7k) on the Wing, or connect a"));
    Serial.println(F("  breakout that has pull-ups. Readings can't be trusted."));
  }

  // --- 2. The two monitors ---
  wing.settings.battery_mAh = BATTERY_MAH; // settings come before begin()
  wing.settings.full_max_mA = JP1_CUT ? 55 : 110; // "full" = less than this
  wing.begin();

  Serial.print(F("INA228 (0x44): "));
  Serial.println(wing.foundINA228() ? F("found") : F("NOT found"));
  Serial.print(F("INA226 (0x41): "));
  Serial.println(wing.foundINA226() ? F("found") : F("NOT found"));

  // Is the battery monitor missing? The most common reason is no battery.
  if (!wing.foundINA228()) {
    // The INA228 is powered from the battery side
    Serial.println(F("  Is a battery connected to the Wing?"));
  }

  scanI2C();
  Serial.println(F("\nSend b = booster, l = LED colours, f = battery is full\n"));
}

/**************************************************************************/
/*!
    @brief  Runs over and over. Handles the letters you send, and prints all the
            readings every PRINT_EVERY_MS. It never sleeps, so this sketch is
            not for running on the battery for long.
    @return Nothing
*/
/**************************************************************************/
void loop() {
  // Did you send a letter from the Serial Monitor?
  if (Serial.available()) {
    handleKey(Serial.read());
  }

  static uint32_t last_print = 0;
  // First time, or long enough since the last reading?
  if (last_print == 0 || millis() - last_print >= PRINT_EVERY_MS) {
    last_print = millis();
    // Did we get new values?
    if (wing.read()) {
      printReading();
      wing.showStatus();
    } else {
      Serial.println(F("No answer from the INA228"));
      wing.begin(); // maybe the battery was connected just now
    }
  }
}

/**************************** Helper functions ******************************/

/**************************************************************************/
/*!
    @brief  Prints the latest readings on one line, and warns if the battery is
            charged too fast or too cold. Called by loop() after wing.read().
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
  Serial.print(F(" V  "));
  Serial.print(wing.reading.battery_mA, 1); // positive = charging
  Serial.print(F(" mA  "));
  Serial.print(wing.reading.percent, 1);
  // "about" until the battery has been full once
  Serial.print(wing.reading.percent_exact ? F(" %") : F(" % (about)"));

  Serial.print(F("  |  Solar "));
  Serial.print(wing.reading.solar_V, 2);
  Serial.print(F(" V  "));
  Serial.print(wing.reading.solar_mA, 1);
  Serial.print(F(" mA"));

  // LOAD: about 4.4 V = solar or USB runs the board, near battery = battery
  Serial.print(F("  |  LOAD "));
  Serial.print(wing.reading.load_V, 2);
  Serial.print(F(" V  from "));
  Serial.print(wing.sourceName());

  Serial.print(F("  |  LED "));
  Serial.print(wing.batteryColor(wing.reading.battery_V)->name);

  Serial.print(F("  |  "));
  Serial.print(wing.reading.board_C, 1);
  Serial.println(F(" C"));

  // The Wing has no battery temperature sensor as built, so keep an eye on this
  // Is it below freezing, with current going into the battery?
  if (wing.reading.board_C < 0 && wing.reading.battery_mA > 5) {
    Serial.println(F("WARNING: charging below 0 C damages the battery!"));
  }
}

/**************************************************************************/
/*!
    @brief  Does what you ask for with a letter in the Serial Monitor: b
            switches the booster, l shows all the colours, f sets the charge to
            100 %. Other letters do nothing. Called by loop().
    @param  key The letter
    @return Nothing
*/
/**************************************************************************/
void handleKey(char key) {
  switch (key) {
  case 'b':
    // Is it on now? Then turn it off, otherwise on.
    if (booster) {
      wing.boosterOff();
      booster = false;
    } else {
      booster = wing.boosterOn(); // says no if the battery is low
    }
    Serial.print(F("Booster is "));
    Serial.println(booster ? F("ON") : F("off"));
    break;

  case 'l':
    // Step down through the voltages and show each new colour
    for (float volts = 4.2; volts > 3.2; volts -= 0.1) {
      Serial.print(volts, 1);
      Serial.print(F(" V = "));
      Serial.println(wing.batteryColor(volts)->name);
      wing.setPixel(wing.batteryColor(volts)->color);
      delay(500);
    }
    wing.setPixel(0);
    break;

  case 'f':
    wing.setCharge_mAh(BATTERY_MAH);
    Serial.println(F("State of charge set to 100 %"));
    break;
  }
}

/**************************************************************************/
/*!
    @brief  Asks every possible I2C address if there is somebody there, and
            prints those that answer, with the names of the chips we know.
            Useful to see if your own sensor is connected right. Called once by
            setup(), after wing.begin().
    @return Nothing
*/
/**************************************************************************/
void scanI2C() {
  Serial.println(F("Everything on the I2C bus:"));
  for (uint8_t address = 1; address < 127; address++) {
    Wire.beginTransmission(address);
    // Did a chip answer? 0 means yes.
    if (Wire.endTransmission() == 0) {
      Serial.print(F("  0x"));
      // Only one digit? Add a zero, so that it looks like 0x0B.
      if (address < 16) {
        Serial.print('0');
      }
      Serial.print(address, HEX);
      // Is it one that we know?
      if (address == 0x44) {
        Serial.print(F("  INA228, battery"));
      } else if (address == 0x41) {
        // The solar monitor on the Wing
        Serial.print(F("  INA226, solar"));
      } else if (address == 0x36) {
        // The gauge chip on most ESP32-S2 and S3 Feathers
        Serial.print(F("  MAX17048, the Feather's battery monitor"));
      } else if (address == 0x0B) {
        // The gauge chip on some earlier ones
        Serial.print(F("  LC709203F, the Feather's battery monitor"));
      }
      Serial.println();
    }
  }
}
