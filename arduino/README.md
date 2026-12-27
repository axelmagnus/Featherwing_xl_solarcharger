# Arduino examples

Low power example code for the Solar Featherwing, as a small Arduino library
with four examples.

> **Not yet tested in hardware**, like the board itself.

| Example | What it does | Boards | WiFi |
|---|---|---|---|
| `01_solar_test` | **Start here.** Is everything connected and working? | all | no |
| `02_solar_deepsleep` | Low power: measure, then sleep | all | no |
| `03_solar_adafruitio` | The same, and sends the readings to Adafruit IO | boards with WiFi | yes |
| `04_battery_tuning` | Measures your battery's real capacity | ESP32 boards | yes |

**In which order?** Run example 1 first, to see that everything works. With an ESP32 board,
then run example 4 once and type its `BATTERY_MAH` into example 2 or 3. You can skip
example 4 and use the capacity printed on the battery, but the percentage gets less exact.

**`01_solar_test`** checks the I2C pull-ups, looks for both monitors, lists everything on
the I2C bus and then prints all readings every 2 seconds. It never sleeps. Send a letter
from the Serial Monitor (115200 baud): `b` switches the booster, `l` shows the NeoPixel
colours, `f` says that the battery is full right now.

**`02_solar_deepsleep`** wakes up, measures, flashes the NeoPixel, runs the booster if you
have one, and sleeps for 5 minutes (1 hour when the battery is low). You choose what to
shut down. It prints the average battery current of each sleep, so you see what the sleep
really costs.

**`03_solar_adafruitio`** does the same every 10 minutes and sends 7 readings to Adafruit
IO. WiFi is on only while sending, and stays off when the battery is low.

**`04_battery_tuning`** drains a full battery once to find its real capacity, see
[Battery tuning](#battery-tuning).

## Install

1. Copy the folder `Solar_Featherwing` into your Arduino `libraries` folder
   (usually `Documents/Arduino/libraries`) and restart the Arduino IDE.
2. In the Library Manager, install **Adafruit INA228 Library**, **Adafruit
   NeoPixel**, **Adafruit LC709203F** and **Adafruit SleepyDog Library**. Say yes to
   installing what they depend on. For examples 3 and 4, also **Adafruit IO Arduino**. On M0
   WiFi add **WiFi101**, and with an AirLift FeatherWing add
   [Adafruit's WiFiNINA](https://github.com/adafruit/WiFiNINA).
3. Pick your Feather under Tools -> Board. The pins follow by themselves.
4. Open File -> Examples -> Solar Featherwing.

There is no Adafruit library for the INA226, so a small driver is included.

### Battery safety

At the top of each example, set these for **your** battery before you connect it:

| Setting | What to enter |
|---|---|
| `BATTERY_MAH` | the capacity printed on the battery |
| `BATTERY_MAX_CHARGE_C` | the maximum charge current from its datasheet, as a C-rate: `1.0` for 1C. If it is given in mA, divide by the capacity. If you can't find it, use `0.5` |
| `JP1_CUT` | 0 as built (about 1 A), 1 if you have cut JP1 (about 0.5 A) |
| `CUT_OFF_VOLTAGE` | only in example 4: the "discharge cut-off voltage" from the datasheet. If you can't find it, use `3.00`, or `3.20` to be gentler |

The code can't look up your battery. It only checks the numbers you type: if the Wing
could charge faster than they allow, the sketch doesn't compile. It also prints a
warning if it measures too much current. **It can't stop or slow the charging**, only
JP1 can. See [Charge current and jumpers](../README.md#charge-current-and-jumpers).

### Passwords

Examples 3 and 4 each need a `config.h` in their own folder. Copy `config.example.h`,
name the copy `config.h` and fill it in. Git ignores `config.h`, so your passwords stay on your computer.

## Boards

| Feather | Booster pin | LOAD is read with | NeoPixel | I2C pull-ups | WiFi |
|---|---|---|---|---|---|
| ESP32-S2 and S3, plain, TFT and Reverse TFT | D11 | gauge chip on I2C | yes | on the Feather | yes |
| ESP32 V2 | GPIO 27 | A13 | yes | **fit R13 and R14** | yes |
| HUZZAH32 | GPIO 27 | A13 | none | **fit R13 and R14** | yes |
| M0 Basic, M0 WiFi | D11 | A7 (same pin as D9) | none | **fit R13 and R14** | M0 WiFi only |
| M0 Express | D11 | A7 (same pin as D9) | yes | **fit R13 and R14** | no |
| M4 Express | D11 | A6 | yes | **fit R13 and R14** | with an AirLift FeatherWing |

- Instead of fitting R13 and R14, you can connect any breakout that has pull-ups.
- **The AirLift FeatherWing uses D11** for its BUSY signal, so it can't be combined
  with a booster on the EN hole.
- All this is collected in `src/Solar_Featherwing_Boards.h`.

## Deep sleep: what to shut down

```cpp
wing.deepSleep(300);                          // normal: keep counting charge
wing.deepSleep(300, SOLARWING_SLEEP_LOWEST);  // everything off
wing.deepSleep(300, SOLARWING_OFF_INA226 | SOLARWING_OFF_BOOSTER); // your own mix
```

| Flag | Turns off | Saves about | Note |
|---|---|---|---|
| `SOLARWING_OFF_INA226` | solar monitor | 330 uA | nothing is lost |
| `SOLARWING_OFF_INA228` | battery monitor | 640 uA | **stops counting charge** |
| `SOLARWING_OFF_GAUGE` | the Feather's gauge chip (S2, S3) | 20 uA | 0.3 s longer awake after each sleep |
| `SOLARWING_OFF_NEOPIXEL` | NeoPixel and its power | 1 mA | M0 Express and M4 can't cut its power |
| `SOLARWING_OFF_I2C_POWER` | STEMMA QT, TFT, I2C pull-ups | depends on what is connected | ESP32-S2, S3 and V2 |
| `SOLARWING_OFF_BOOSTER` | booster | depends on the booster | |

Typical values from data sheets, not measured. Example 2 prints the real average
battery current during each sleep. The INA228's offset can make that up to about
0.07 mA wrong.

On the ESP32 boards the sketch restarts from `setup()` after the sleep. On M0 and M4
it carries on after `deepSleep()`.

**Uploading to a sleeping Feather:** on ESP32-S2 and S3, hold BOOT (D0 on the TFT
boards), tap RESET and let go. On M0 and M4, double-tap RESET.

## State of charge

The INA228 counts the charge in and out, also during sleep and resets. The first
percentage is a guess from the battery voltage. It becomes exact once the battery has
been full (or empty), and is corrected each time that happens.

The starting point is kept in registers of the INA228 that the Wing doesn't use. So it
is lost only when the battery is unplugged, and it works the same on all boards. Two
things to know:

- Set `BATTERY_MAH` to your battery's capacity. The printed one is a good start, and
  [Battery tuning](#battery-tuning) measures the real one.
- Adafruit's own INA228 example resets the chip, and with it the count.

## Battery tuning

`04_battery_tuning` counts the charge that comes out of a full battery until it is empty.
Do it once per battery, and perhaps again when the battery gets old.

1. Upload it with the battery in the Wing. Leave USB in until the NeoPixel blinks **blue**
   (full).
2. Unplug USB and solar. The test starts by itself. Leave them unplugged, or the test
   has to start again.
3. Wait. WiFi is the load, roughly 100 mA, so a 1500 mAh battery can take 15 hours.
   Readings go to Adafruit IO once a minute, and to a log in flash.
4. When the battery gets low, WiFi makes the Feather brown out and restart. After 5
   brownouts in a row WiFi stays off, the NeoPixel turns **steady red**, and the test goes
   on with the log only. Don't press RESET now: it counts as a brownout.
5. The test is done at `CUT_OFF_VOLTAGE` (3.00 V), or after 5 more brownouts in a row. The
   NeoPixel goes off and the Feather sleeps. Once a minute it wakes up and **blinks its
   small red LED** for 3 seconds, twice a second. When the battery is too low even for
   that, it stays dark.
6. Plug in USB to read the result and **recharge the battery**. Don't leave it empty.

| Light | Meaning |
|---|---|
| NeoPixel blinks yellow | battery not full, connect USB |
| NeoPixel blinks blue | full, unplug USB to start |
| NeoPixel flashes every 10 s | testing, the colour shows the battery |
| NeoPixel steady red | battery low, WiFi off, logging to flash only |
| Red LED blinks | done, plug in USB |
| Red LED steady, with USB | `battery.csv` is saved and ready to download |

The HUZZAH32 has no NeoPixel, only the red LED. The charger has a light of its own.

> **Is 3.0 V safe?** It is the usual lower limit for a LiPo, and fine for a test like this
> now and then. Look up the "discharge cut-off voltage" in your battery's datasheet, and
> use that if it is higher. Stopping at 3.2 V is gentler and costs very little capacity.
> Below 3.0 V the battery is damaged, a little more each time and the lower it gets, and
> after a really deep discharge it can be dangerous to charge. The sketch doesn't compile
> with less than 3.0. Don't rely on the battery's own protection circuit: many cut off
> only at about 2.4 V.

Without WiFi or Adafruit IO the test still works, you just don't get the graphs.

### Read the log and the result

Plug in USB and press RESET. When the red LED stays on, the log is saved in the Feather's
flash as `battery.csv`. The first time can take a few seconds more.

**The result:** open the Serial Monitor at 115200 baud. The CSV comes first, then the
result.

| Send | What it does |
|---|---|
| `p` | print it again |
| `n` | new test. The old log is erased when that test starts |
| `e` | save `battery.csv` even if there are other files in the flash. **May erase them** |
| `f` | before a test: the battery is full, don't wait for the charger |

**Download the file** with [ESPConnect](https://thelastoutpostworkshop.github.io/ESPConnect/),
which runs in the browser with nothing to install:

1. Close the Serial Monitor, only one program can use the port. Open ESPConnect in Chrome,
   Edge or another Chromium browser. Safari and Firefox don't work.
2. Click **Connect** and choose the Feather. If it doesn't connect, hold BOOT (D0 on the TFT
   boards), tap RESET, let go of BOOT and try again.
3. Open the file system: **FATFS** on the ESP32-S2 and S3 with the standard partition
   scheme, **LittleFS** on the ESP32 V2 and HUZZAH32. Download `battery.csv`. Don't choose
   format or erase.
4. Press RESET to start the sketch again.

If the flash already has other files, such as from CircuitPython, the LED stays off and the
sketch asks before it uses that space.

**Or copy and paste** the lines between the two `-----` lines in the Serial Monitor into a
file that ends with `.csv`.

The file opens in Excel, Numbers or Google Sheets.

```
minute,battery_V,rest_V,mA,mAh,wifi,brownouts
0,4.165,4.180,-100,0,1,0
3,4.162,4.177,-100,5,1,0
```

| Column | What |
|---|---|
| `battery_V`, `rest_V` | battery voltage, and what it would be without the load |
| `mA` | average current since the last minute, negative = draining |
| `mAh` | drained so far |
| `wifi` | 1 = on, 0 = turned off after 5 brownouts |
| `brownouts` | how many so far |

There is a line every 3 minutes for a 1500 mAh battery, and every minute below 3.50 V.

The result gives you the `BATTERY_MAH` for the other examples. It counts down to 3.20 V,
because that is what they call empty. It also tells at which voltage WiFi gave up, which
helps you choose `LOW_BATTERY_VOLTS` in example 3, and prints a voltage curve for
`lipo_curve[]` in `Solar_Featherwing.cpp`.

The log stays in flash without power, and when you upload another sketch, unless **Tools ->
Erase All Flash Before Sketch Upload** is on. It is erased when a new test starts.

### On Adafruit IO

| Feed | What |
|---|---|
| `solar-battery-volts`, `solar-battery-ma` | shared with example 3. The current is the average of the last minute |
| `tuning-used-mah` | drained so far |
| `tuning-rest-volts` | the battery voltage without the effect of the load |
| `tuning-status` | started, 3.20 V passed, back after brownouts, stopped or done |

**Faster:** a 15 ohm, 5 W resistor between the Feather's BAT and GND adds about 250 mA.
**It gets hot, and the sketch can't switch it off**, so it goes on draining
below the cut-off. Stay nearby and disconnect it when the NeoPixel turns red (on the
HUZZAH32, which has none, don't use it). Don't drain much faster than that: the voltage
sags under a heavy load, and the capacity comes out too low.

## Power source

`wing.reading.source` compares LOAD, seen by the Feather's battery monitor, with the
battery voltage and current. A USB source that is too weak for the load can't be told
from running on the battery.

## NeoPixel colours

One flash, or two when the battery is charging. Then it goes dark to save power.

| Battery | Colour |
|---|---|
| 4.10 V and up | blue, full |
| 3.90 V | teal |
| 3.70 V | green |
| 3.55 V | yellow |
| 3.40 V | orange |
| below 3.40 V | red, charge it |

Change the table `colors[]` in examples 2 and 3. All other limits are in
`solarwing_settings_t` in `Solar_Featherwing.h`. Set them in your sketch before
`begin()`:

```cpp
wing.settings.booster_min_volts = 3.60;
wing.settings.led_brightness = 5;
```

## License

The code is under the MIT license.
