# Solar Featherwing

A FeatherWing that charges a single-cell LiPo from a small solar panel (or from
USB), powers the Feather, and measures what comes in from the panel and what goes
in and out of the battery. 2 layers, 50.8 x 22.86 mm.

> **This design has not yet been tested in hardware.**

> **DANGER: connect the battery to this Wing's JST, never to the Feather's JST.**

> **Don't order yet.** The board has changed (new breakout pads, I2C pull-ups). The
> files in `manufacturing/`, the Fusion 3D model and the board pictures below are
> still from the previous version.

| Top | Bottom |
|---|---|
| ![Top side](assets/board_top.png) | ![Bottom side](assets/board_bottom.png) |

*(Previews drawn from the manufacturing files, without components.)*

## Powering things

The Wing drives the Feather's **BAT** pin, so the Feather's JST connector becomes
a **power output**.

| Take power from | You get | Good for |
|---|---|---|
| Feather's JST | with solar or USB: about **4.4 V** (4.3-4.5 V). Without: battery voltage, about 3.0-4.2 V | motors and servos, usually through a 5 V booster |
| Feather's 3V pin | 3.3 V from the Feather's own regulator, fed from the same LOAD line or from USB | sensors and other small 3.3 V parts |

- When the load needs more than the source can give, the battery helps, and the
  voltage drops to just under battery voltage.
- The 3.3 V regulator is shared with the microcontroller. On many Feathers it is
  rated 500 mA peak, and Wi-Fi takes a large part of that. Don't run motors or
  servos from it. With a nearly empty battery it can no longer hold 3.3 V.

### Booster for servos and similar

There is no booster on the board. Add an external one with two connections:

- Its **power input** goes to the Feather's JST socket.
- Its **EN** (enable) pin goes to the hole marked **EN** on this Wing, next to the
  battery socket. The wire can be soldered from either side.

Then switch it from your code with the pin at the Feather's D11 position:

| Set the pin | The booster is |
|---|---|
| LOW | **on** |
| HIGH | off |
| not driven (boot, deep sleep, never set in code) | off |

```cpp
pinMode(11, OUTPUT);      // use your board's number for the D11 position
digitalWrite(11, LOW);    // booster ON
digitalWrite(11, HIGH);   // booster OFF
```

LOW for on may look backwards, so the pin is marked **EN** with a bar over it on the
silkscreen.

**Which boosters work:** any with an EN pin that switches the booster off when that
pin is grounded. Your code doesn't drive EN directly. A transistor on the Wing does:

| D11 | The Wing's **EN** hole | The booster is |
|---|---|---|
| LOW | released, so it goes high | on |
| HIGH, or not driven (boot, deep sleep) | connected to ground | off |

That includes Adafruit's
[PowerBoost 500](https://learn.adafruit.com/adafruit-powerboost),
[PowerBoost 1000](https://learn.adafruit.com/adafruit-powerboost-1000-basic/pinouts)
and [MiniBoost TPS61023](https://www.adafruit.com/product/4654). Some other boosters
have no EN pin and can't be switched this way.

The booster's supply current passes through the Wing. It is laid out for about 2 A
peaks, enough for a couple of small servos, **not for 3-4 A loads**.

### Booster during boot and deep sleep

The booster stays off while the Feather boots or is in deep sleep, because the pin is
not driven and the Wing pulls the transistor's gate up to 3.3 V. **You don't need any
code for this.** After waking, set the pin LOW again when you need the booster. Don't
use the ESP32's pin hold to keep it LOW during sleep, unless you want the booster to
stay on.

This relies on the 3.3 V rail. If you shut the 3.3 V regulator off with the Feather's
EN pin, the booster turns on. The power monitors are not affected by any of this; see
[Deep sleep current](#deep-sleep-current) for shutting them down.

## Which Feathers fit?

It uses only standard Feather positions: BAT, USB, 3V, GND, RST, SDA, SCL and the
pin at the "D11" position (booster control). The "D10" and "D6" positions are only
brought out to the [breakout pads](#breakout-pads). Nothing has been tried on real
hardware yet.

| Feather | Booster pin is | Note |
|---|---|---|
| ESP32-S2 and S3, including TFT and Reverse TFT | D11 | what it was designed around. Set `TFT_I2C_POWER` / `I2C_POWER` high before using I2C |
| ESP32 V2 and HUZZAH32 | GPIO 27 | |
| RP2040 | D11 | |
| M0 and M4 | D11 | |
| nRF52840 Express | D11 | |
| **nRF52840 Sense** | D11 | **address clash:** its humidity sensor is at 0x44, the same as the battery monitor |

**I2C pull-ups.** The Wing has its own (R13 and R14, 4.7 k to 3.3 V), so it also
works on Feathers that have none. Pull-ups on the Feather or on other boards on the
same bus can stay.

## Breakout pads

A row of six holes with 2.54 mm pitch, at the end of the board by the RST button.
From the end nearest SDA:

| Silkscreen | ESP32-S2 / S3 | ESP32 V2 / HUZZAH32 | What |
|---|---|---|---|
| NTC 10K (two holes) | | | battery temperature sensor, see [below](#charge-current-and-jumpers) |
| 3V3 | 3V | 3V | 3.3 V from the Feather |
| 10/33 | GPIO 10 | GPIO 33 | free GPIO, analog input |
| 6/32 | GPIO 6 | GPIO 32 | free GPIO, analog input |
| GND | GND | GND | ground |

Both GPIOs are on ADC1 on these four chips, so `analogRead()` works while Wi-Fi is
on. On M0, M4, RP2040 and nRF52840 Feathers the same holes are **D10 and D6, digital
only**.

**Example, measuring light:** put a photoresistor between **3V3** and **10/33**, and a
10 k resistor between **10/33** and **GND**. More light gives a higher reading. Don't
let the resistor's leg touch the 6/32 hole on the way.

```cpp
int light = analogRead(10);   // 33 on ESP32 V2 and HUZZAH32
```

These holes are at the end that sits over the Feather's antenna. The effect has not
been measured. If Wi-Fi range drops with wires attached, lead them away from that end.

The Feather's own battery monitor, if it has one, sits on the BAT pin. Here it
sees the LOAD voltage and not the battery, so use the INA228 for the battery and
ignore the Feather's battery percentage. The LOAD voltage is still useful:

| LOAD reads | Meaning |
|---|---|
| about 4.4 V | solar or USB is carrying the load |
| between 4.4 V and the battery voltage | the source is struggling |
| at or just below the battery voltage | running on the battery |

Compare it with the battery voltage from the INA228. A nearly full battery is close
to 4.4 V itself, so check the INA228 current too: it shows whether the battery is
charging or discharging.

## How it works

```
Solar 5-8.5 V --> shunt (INA226) --|>|--+
                                        +--> BQ24074 charger --> LOAD --> Feather BAT pin
Feather USB ------------------------|>|-+          |
                                                   v
                                            shunt (INA228)
                                                   |
                                                   v
                                        LiPo on this Wing's JST
```

[Schematic as PDF](assets/Solar_Featherwing_schematic.pdf). LOAD is called `OUT`
in the schematic.

![Schematic](assets/schematic.png)

### Load sharing

The charger is a TI BQ24074 with **load sharing** (TI calls it power-path
management). With solar or USB connected, the LOAD is powered from that source
and the battery charges with what is left over. When the LOAD needs more than
the source can give, or there is no source, the battery supplies it.

Solar and USB each go through their own SS34 Schottky diode. The diodes stop the
two sources feeding each other, and stop current flowing back out into a dark
panel.

### Input current limit

Picked automatically:

| Connected | Input limit |
|---|---|
| Solar only | about 1.07 A typical, up to 1.15 A |
| USB, with or without solar | 500 mA |

So while USB is plugged in, a strong panel is also held to 500 mA.

### Charge current and jumpers

> **Fire risk: check your battery's maximum charge current first.** Charging a LiPo
> faster than it is made for can make it swell or catch fire.

Charging is up to about **1 A** at 4.2 V as built. For about **0.5 A**, cut the bridge
on **JP1**, marked `CUT=0.5A`. **Software can't change this:** the charger's settings
are not connected to the Feather's pins.

Look for "max charge current" in the battery's datasheet. It is often given as a
C-rate: 1C is the capacity in one hour, so 1500 mA for a 1500 mAh battery. If you
can't find it, assume 0.5C. With some margin for the charger's tolerance:

| Battery's max charge current | JP1 |
|---|---|
| 1100 mA or more | leave as it is |
| 550 to 1100 mA | **cut it** |
| below 550 mA | **don't use this battery** with the Wing |

For common sizes that means:

| Battery | If its max is 1C | If its max is 0.5C, or unknown |
|---|---|---|
| 500 mAh | don't use | don't use |
| 1000 mAh | cut JP1 | don't use |
| 1500 mAh | leave JP1 | cut JP1 |
| 2500 mAh | leave JP1 | leave JP1 |

Example: this [1500 mAh battery](https://www.electrokit.com/batteri-lipo-3.7v-1500mah)
has a maximum of 1C (1500 mA), so JP1 can stay as it is. Its *standard* charge current
is only 0.2C (300 mA). Slower charging is gentler on the battery, so cutting JP1 is
still a good choice.

**Don't count on a small panel to keep the current down.** A 2 W panel gives about
330 mA, but a 6 W panel can give 930 mA. Set JP1 for the battery, not for the panel.

The [Arduino examples](arduino/README.md#battery-safety) ask for the battery's limit
and JP1, and don't compile if the two don't match.

**There is no battery temperature protection as built.** Don't charge a cold
(below 0 C) or hot battery. To add a sensor, cut the bridge on **JP3** (marked
`CUT TO USE NTC`) and connect a 10 k NTC (103AT type) to the two holes marked
**NTC 10K**. Its two legs can go either way round. It has to sit against the battery.

![Where to cut](assets/Jumper%20cuts.png)

The charger's safety timer is active (5 hours of fast charge), so a very large
battery on a weak source may need the input unplugged and reconnected to finish.

## Solar panel

3.5 x 1.1 mm DC jack, **centre positive**, 5-8.5 V. That includes the panel's
*open-circuit* voltage. These Adafruit panels have that plug:

| Panel | Rated current |
|---|---|
| [6 V 1 W](https://www.adafruit.com/product/3809) | 180 mA |
| [6 V 2 W](https://www.adafruit.com/products/200) | 330 mA |
| [6 V 3.5 W](https://www.adafruit.com/products/500) | 530 mA |
| [6 V 6 W](https://www.adafruit.com/products/1525) | 930 mA |

- **No surge protection is fitted.** For long cables to the solar panel, outdoors, you can solder an
  SMAJ8.5A ([LCSC C283972](https://www.lcsc.com/product-detail/C283972.html)) on
  the two empty **D3** pads, just inboard of the DC jack. Seen from the top with the
  jack at the left, its marked end (cathode) goes on the upper pad. It clamps spikes. It is not proper reverse polarity protection.
- This is **not an MPPT charger**: it doesn't hold the panel at the voltage where
  the panel gives the most power. When the board wants more current than the panel
  can give, the panel's voltage sags towards the battery voltage. It still charges,
  with less power than the panel is rated for.

## Battery

One LiPo/Li-ion cell on the Wing's JST-PH. **Check the polarity** against the
silkscreen, and use a protected cell. **Check its maximum charge current** too, see
[Charge current and jumpers](#charge-current-and-jumpers).

## LEDs

| LED | Colour | Lit when |
|---|---|---|
| CHG | yellow | the battery is charging. Off when done. Blinks if the charger's safety timer runs out |
| PWR GOOD | white | the charger sees good input power from solar or USB (its PGOOD signal) |

PWR GOOD says that the input voltage is high enough to charge from, not how much the
panel delivers. Read the INA226 for that.

## Measuring

| Chip | I2C address | Measures |
|---|---|---|
| INA226 | 0x41 | solar voltage and current |
| INA228 | 0x44 | battery voltage, current, and charge in and out (for SoC) |

**State of charge (%) is not calculated by the chip.** The INA228 keeps a running
total of the charge that has passed in and out (coulomb counting), and your code
turns that into a percentage using the battery's capacity and a known starting
point, such as "full". The [Arduino library](arduino/README.md#state-of-charge)
does this for you. Positive current means charging. The INA228 is powered from the battery
side, so it keeps counting while the Feather sleeps.

Adafruit's INA228 libraries can be used to read it.

## Deep sleep current

Estimated from data sheet typical values, **not measured**. Battery only, no sun
and no USB:

| Setup | About |
|---|---|
| ESP32-S2 Reverse TFT Feather alone, deep sleep (Adafruit's figure) | 40-50 uA |
| Feather + Wing, both monitors left running | 1 mA |
| Feather + Wing, INA226 shut down, INA228 counting | 0.7 mA |
| Feather + Wing, both monitors shut down | 60 uA |
| Wing and battery, no Feather | 0.65 mA |

The monitors are the big users: INA228 about 640 uA, INA226 about 330 uA. Both
can be put in shutdown by software over I2C. Turning off `TFT_I2C_POWER` does
**not** switch them off: the INA226 runs from the Feather's 3V pin and the INA228
from the battery. So send the shutdown commands first, then turn off I2C power and
sleep. The [Arduino library](arduino/README.md#deep-sleep-what-to-shut-down) does
this for you. CircuitPython code is to come.

A shut down INA228 does not count charge, so keep it running if you want SoC.
Without a Feather it runs by default: shut it down before removing the Feather,
or unplug the battery for storage.

## Ordering and assembly

Everything needed is in [`manufacturing/`](manufacturing/): gerbers, BOM and
placement (CPL) file for JLCPCB.

1. Upload the gerber zip at [jlcpcb.com](https://jlcpcb.com).
2. Turn on **PCB Assembly** (Economic, top side).
3. The DC jack needs **4 plated slots**. They are in the drill file. Check that
   the gerber viewer shows them, and add the order remark
   "4 plated slots for DC jack".
4. Upload `BOM.csv` and `CPL.csv`, and check the placement preview, especially
   which way round the LEDs, diodes and chips sit.

If you make your own manufacturing files from the Fusion design, the slots come out
as round holes and the jack will not fit. Use the gerbers here.

Prices with lead-free HASL, **without shipping and taxes**:

| Order | About |
|---|---|
| 5 boards, 2 of them assembled | US$47 |
| 10 boards, all assembled | US$110 |

Worked out from JLCPCB quotes of 27 December 2026. Prices and stock change, so
check that all parts are in stock when you order.

You order and solder these yourself:

| Part | LCSC |
|---|---|
| J1, DC jack 3.5 x 1.1 mm | [C2880564](https://www.lcsc.com/product-detail/C2880564.html) |
| J2, JST-PH 2-pin battery socket | [C295747](https://www.lcsc.com/product-detail/C295747.html) |
| Feather headers, 16 and 12 pins (stacking headers if a Wing goes on top) | |

The breakout holes can stay empty. The **RST** button is wired to the Feather's
reset pin.

## Mounting

Four M2.5 holes in the standard FeatherWing positions. Normally it's enough to
screw down the Feather underneath. If you use the holes on this Wing, **use nylon
screws**: a metal screw or washer could scratch through the solder mask and cause
a short.

## Files

| Path | What |
|---|---|
| [`assets/Solar_Featherwing_schematic.pdf`](assets/Solar_Featherwing_schematic.pdf) | schematic |
| [`assets/fusion/`](assets/fusion/) | Fusion 3D model of the board (`.f3d`), without component bodies |
| [`manufacturing/`](manufacturing/) | gerbers, BOM, CPL |
| [`arduino/`](arduino/) | Arduino library with four examples |
| [`circuitpython/`](circuitpython/) | example code, to come |

## License and disclaimer

Licensed under CERN-OHL-P v2. Provided as is, without warranty. You build and use
it at your own risk, especially with lithium batteries. This design has not yet
been tested in hardware.
