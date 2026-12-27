/************************ Your secrets go in config.h ***********************/

// This file is only an example. Do NOT put your passwords in it.
//
//   1. Make a copy of it in the same folder.
//   2. Name the copy  config.h
//   3. Fill in the copy.
//
// Git ignores config.h (see .gitignore), so it never ends up on GitHub.

/**************************** Adafruit IO ***********************************/

// Get your key at io.adafruit.com: the yellow key icon
#define IO_USERNAME "your_username"
#define IO_KEY "your_key"

/******************************* WiFi ***************************************/

// 2.4 GHz networks only. The ESP32-S2, S3 and ESP32 have no 5 GHz radio.
#define WIFI_SSID "your_ssid"
#define WIFI_PASS "your_pass"

/************************ Only for M0 and M4 ********************************/

// The ESP32 boards have WiFi built in: leave both of these alone.

// Feather M0 WiFi (ATWINC1500): install the library "WiFi101", and remove the
// slashes on the next line
// #define USE_WINC1500

// M4 or M0 with an AirLift FeatherWing: install Adafruit's version of WiFiNINA
// (github.com/adafruit/WiFiNINA), and remove the slashes on the next line.
// The AirLift uses D11 too, for its BUSY signal, so you can't have a booster
// on the EN hole at the same time.
// #define USE_AIRLIFT
