# TIG spot-weld timer (ESP32-S3)

Adds a spot/tack-weld function to a TIG welder. An ESP32-S3 watches a trigger
input (foot switch, button or logic signal). On each trigger press it closes
the welder's **torch-switch input** for a fixed, pre-set time and then opens
it again, so every spot gets the same arc time. Keep the trigger held and it
switches to **continuous mode**: arc, pause, arc, pause... until you let go.

The on-board LCD and a web page over Wi-Fi show the status. The
web **Setup** page sets pre-flow, post-flow, the weld pulse (arc time) and
the repeat period for continuous mode.

```
trigger (active-low) ‾‾\_____________________________________________/‾‾‾‾‾‾‾‾
torch switch         ____/‾‾‾‾‾‾‾‾‾‾\____________________/‾‾‾\_______/‾‾‾\________
                         :pre : arc :<--- hold 1 s ----->:arc:<pause>:arc:
                         : single mode                   : continuous    : single
                                       (pause = repeat period, default 0.5 s)
```

**Single mode** (a short press): one press gives one spot.

- From cold (gas off), the torch switch closes for **pre-flow + arc**:
  700 ms with the defaults. The welder strikes the arc only after its
  pre-flow, so the pulse has to cover both.
- While the welder is still in **post-flow**, the gas is already on and the
  welder strikes at once. A press then fires **immediately** and closes the
  switch for the **arc time only**: 300 ms with the defaults. The LCD shows
  **GAS ON 3s** while this applies.
- If you release the trigger within 1 s after the arc ends, the unit stays in
  single mode and the next press fires the next spot.

**Continuous mode** (keep holding): if the trigger is still held **1 s after the
arc ends**, the unit keeps firing arcs. Each arc starts one **repeat period**
(default 500 ms) after the previous arc ended. The first one never starts
before the 1 s hold is over, so with a period under 1 s it fires the moment
continuous mode starts.

- **Release the trigger** to stop. That returns to single mode. An arc that has
  already started always runs its full time; no new arc starts after the
  release.
- **Every repeat is arc-only.** The repeat period can't be longer than the
  post-flow minus 0.2 s, so each arc starts while the welder's gas is still on.
  With a 4 s post-flow, the maximum is 3790 ms. The Setup page shows the
  maximum for the post-flow you enter and won't save a longer period.
- For the same reason the post-flow must be at least 1.3 s: the 1 s hold plus
  the 0.2 s margin, so even the first repeat starts with the gas on.

**How it behaves**

- Each pulse has a fixed width, however long the trigger is held.
- After the press, the input must stay active for `TRIGGER_CONFIRM_MS` before the
  pulse fires. That rides out contact bounce and rejects HF-start spikes. A
  release only counts once the input stays released for `TRIGGER_RELEASE_MS`.
- Close to the end of post-flow (±`POSTFLOW_MARGIN_MS`, 200 ms), the unit
  can't be sure whether the welder will run pre-flow again. A press there waits
  (orange **WAIT**, at most 0.4 s) until post-flow has surely ended and then
  fires a full pre-flow + arc spot. That way no spot ever gets 400 ms of extra
  arc.
- The torch switch always stays open at least `TORCH_MIN_OPEN_MS` (100 ms)
  between two pulses, so the welder sees each release.
- A hardware timer interrupt ends the pulse, typically within tens of
  microseconds of the setting, whatever the trigger does. Wi-Fi traffic
  can't delay it. The LCD, web page and serial log show the measured width
  of every weld.
- Settings changed on the web page apply from the **next** weld. A pulse that is
  already running is never changed.
- **Fail-safe:** if the ESP32 resets or loses power, the output opens. If the
  output is ever closed longer than the pulse + `FAULT_MARGIN_MS`, a separate
  supervisor forces it open and latches a fault until reset.
- Status LED (optional, on GPIO8): **steady on** = armed (single mode);
  **off** = welding, trigger held or continuous mode; **slow blink** = starting
  up; **fast blink** = fault.

### Display (on-board 1.77" ST7735S TFT)

```
+----------------------+
|        ARMED         |  state bar
|        UPTIME        |
|       01:23:45       |  timestamp since power-on, ticks every second
|     PULSE WIDTH      |
|        700 ms        |  torch-switch pulse = pre-flow + arc
|  pre 400 + arc 300   |
|      LAST PULSE      |
|      700.02 ms       |  measured width of the last weld
|   #12 at 01:22:58    |  weld count and when it happened
|  ------------------  |
|   IP 192.168.1.50    |  network address, or Wi-Fi setup name and PIN
+----------------------+
```

The state bar is colour-coded:

| Bar | Meaning |
|---|---|
| Green **ARMED** | Gas off. The next press fires a full pre-flow + arc spot |
| Teal **GAS ON 3s** | The welder is in post-flow. A press now fires an arc-only spot at once. The countdown shows how long that still applies |
| Red **WELDING** | The torch switch is closed |
| Yellow **HOLDING** | Trigger still held after a spot. Release within 1 s for single mode, or keep holding for continuous mode |
| Blue **REPEAT** | Continuous mode, pausing between arcs. Release the trigger to stop |
| Orange **WAIT** | A press came right at the end of post-flow. A full spot follows within 0.4 s |
| Yellow **RELEASE** | The trigger was held at power-up. Release it to arm |
| Grey **STARTING** | Power-up hold-off |
| Red **FAULT** | The output was forced off; reset the board |

The display runs in its own lowest-priority task and only reads the welder's
status, so it can't delay or change a pulse. Every 5 s it re-sends the LCD's
mode registers and repaints the text. That recovers the screen if an HF arc
start scrambles it.

The timestamp counts from power-on, because the board has no real-time clock.

### Network and web pages

The board joins your Wi-Fi network and gets its address from your router by
DHCP. The bottom line of the LCD shows the address. Open it in a browser, or
try **http://tig-spot.local/**. The Ethernet jack is not used. Setting
`NET_MODE` in `config.h` switches back to Ethernet, or turns the network off.

**Fit a 2.4 GHz antenna** to the board's IPEX (U.FL) antenna connector. The
board has no antenna on the PCB, so without one Wi-Fi and Bluetooth only
reach a few centimetres.

#### Wi-Fi setup over Bluetooth (once)

You need the free **ESP BLE Provisioning** app from Espressif (Android or iOS).

1. With no Wi-Fi network stored, the board starts Bluetooth setup. The LCD's
   bottom line alternates every 3 s between the board's Bluetooth name
   (`BLE PROV_TIG_xxxxxx`) and an 8-digit PIN (`BLE PIN 12345678`). The PIN
   is new each time the board starts.
2. In the app, tap **Provision Device**, then **I don't have a QR code**.
   Pick `PROV_TIG_xxxxxx` and enter the PIN. If the serial monitor is open,
   it also prints a QR code you can scan instead.
3. The app lists the Wi-Fi networks the board can see. Pick yours and enter
   its password. The app sends them over an encrypted Bluetooth session.
4. If the board can join, the app says so and the LCD shows `IP …`. The board
   remembers the network across power cycles, and Bluetooth switches off. If
   the password is wrong or the network can't be found, the app tells you and
   you can try again.

**To change the network,** hold the **BOOT** button (S1) for 5 s, then
release it. The board forgets the stored network and restarts into Bluetooth
setup. The LCD shows `Release BOOT button` once the network is forgotten. A
weld in progress is never interrupted: the board waits until it is idle.

While the board is joining a stored network, the LCD shows `WiFi: <name>`.

Avoid welding while the app is sending the network settings. The board
stores them in flash, and that can stretch a pulse that is running at that
moment.

| Page | What it does |
|---|---|
| `/` **Status** | Mirrors the LCD and updates twice a second |
| `/setup` **Setup** | Sets pre-flow, post-flow, the weld pulse (arc time) and the repeat period. Before you save, the page shows the resulting torch-switch times from cold, during post-flow, and in continuous mode |

| Setting | Range | Default |
|---|---|---|
| Weld pulse (arc time) | 10–1000 ms, 10 ms steps | 300 ms |
| Pre-flow | 0.0–5.0 s, 0.1 s steps | 0.4 s |
| Post-flow | 1.3–30.0 s, 0.1 s steps | 4.0 s |
| Continuous mode: repeat period (torch switch open between two arcs) | 100 ms up to post-flow − 0.2 s (at most 5000 ms), 10 ms steps | 500 ms |

- **Pre-flow and post-flow on the Setup page do not change the welder.** They
  tell the timer what the welder is set to. Always set the same values on the
  welder's front panel.
- Saved settings are kept in flash and survive power cycles.
- Writing to flash briefly stalls the processor, so a save waits for a running
  weld pulse to finish. A pulse due during the save (a press, or the next arc
  in continuous mode) waits a few milliseconds and then fires normally.
- There is no password, and no web request can start a weld. Anyone on your
  network who can open the page can change the timing. Keep the timer on a
  trusted network.

JSON API, for scripts:

```bash
curl http://tig-spot.local/api/status
```

```bash
curl http://tig-spot.local/api/settings
```

```bash
curl -d "preflow_ms=400&postflow_ms=4000&arc_ms=300&repeat_ms=500" http://tig-spot.local/api/settings
```

A POST may send any subset of `preflow_ms`, `postflow_ms`, `arc_ms` and
`repeat_ms`; the others keep their values. A repeat period longer than the
post-flow allows is rejected with a message giving the maximum, and
`/api/settings` reports it as `repeat_max_ms`. `/api/status` also reports
`mode` (`single` or `continuous`) and `postflow_left_ms`.

### Diagnostics: HF interference

HF arc starting can upset the ESP32 itself, not just its wiring. In testing
it reset the chip through a watchdog, and it flipped a bit in the chip's
microsecond timer, which made the time jump 9.5 hours. The firmware now
copes with that, and counts it so you can see how much interference gets in.

- **Self-checking clock.** All weld timing reads the microsecond timer
  through a check against a second, independent counter (the FreeRTOS tick).
  If the two disagree by more than `CLOCK_JUMP_LIMIT_MS` (100 ms), the jump
  is a **timer glitch**: it is cancelled out at once, so a running pulse, the
  1 s hold and the post-flow timing carry on as if nothing happened. The
  pulse itself always ends on a separate hardware timer.
- **Status page, below the screen:**
  - the **fault reason**, if the unit is in FAULT. `torch output stayed closed
    X ms, pulse was Y ms` means a real overrun. A huge X would be a timer jump
    that slipped through.
  - the **last reset reason**;
  - **since power-on:** crash, watchdog and brown-out resets, and timer
    glitches (with the size and time of the last one);
  - the **crash record** that ESP-IDF keeps in flash after a crash. The
    numbers can be decoded against the firmware build.
  - **memory:** internal RAM free (and the lowest since boot). The board's
    PSRAM chip is not used by this build: all memory, including the Wi-Fi
    driver's, is the chip's internal RAM.
- **LCD:** the line under LAST PULSE shows the fault reason (e.g. `PULSE TOO
  LONG`), or `reset: WATCHDOG` / `CRASH` / `BROWN-OUT` after an unexpected
  reset. The uptime counts from this boot.
- **Serial log:** `Boot: last reset …` with the same counters, the crash
  record, and a `Timer glitch: …` line for every glitch.
- The counters clear at power-on and when you press RESET (S2).

**Testing an EMI fix:** power the board from a power bank or isolated
charger, not a PC. Power-cycle it, run HF without an arc for a minute or two,
then read the counters on the Status page. Zero resets and zero glitches is
the goal. Change one thing at a time (box, ferrites, cable routing, antenna
position) and compare.

---

## ⚠ Safety first

- **Connect only to the torch-switch (trigger) circuit**, at the welder's torch
  control socket. Don't open the welder. It contains mains voltage and charged
  capacitors.
- **Keep it galvanically isolated.** The ESP32's ground must never connect to
  any welder circuit. The PhotoMOS relay below provides the isolation. Power the
  board from its own isolated 5 V USB adapter, not from the welder, and don't
  leave it on a PC's USB port while the welder runs. With Wi-Fi there is no
  network cable, so one fewer path for HF noise into the board.
- **Keep the welder in 2T.** In 4T mode, a short tap *latches the arc on* until
  the next tap.
- **Holding the trigger keeps striking arcs** (continuous mode) until it is
  released. A jammed foot switch or a shorted trigger cable does the same, so
  keep the welder's power switch within reach. A trigger that is already held
  at power-up never fires: it must be released first.
- HF arc starting puts kilovolt spikes on everything nearby. Follow the EMI notes
  and bench-test the unit before you connect it to the welder.

---

## Hardware

| Part | Example | Notes |
|---|---|---|
| ESP32-S3 main board V1 | Schematic: `doc/主板原理图ESP32_S3_V1.pdf` | Power and flash it through the CH340 Type-C port (J3) |
| PhotoMOS solid-state relay, AC/DC type | Panasonic AQY212EH, Omron G3VM-61A1, Toshiba TLP222A (60 V / ~0.5 A class) | Isolated, polarity-independent, no contact bounce. Check the datasheet ratings against your measurement (step 1) |
| Resistor, 330 Ω | | Drives the relay LED at about 5 mA. Match it to the datasheet's recommended LED current |
| Resistors, 4.7 kΩ and 1 kΩ; capacitor, 100 nF | | Trigger pull-up and RC filter |
| LED and 1 kΩ resistor (optional) | | Status LED. The board has only a power LED |
| Foot switch or button, normally open | | Use twisted or shielded cable |
| 5 V USB power adapter | | Must be isolated, separate from the welder |
| Metal enclosure | | Helps a lot against HF noise |

### Board pins used

| Signal | GPIO | Where | Notes |
|---|---|---|---|
| Trigger input | GPIO6 | J1 pin 8 | Free, not a strapping pin |
| Torch output | GPIO48 | J2 pin 23 | Free, no pull-up on the board, so the relay stays open during reset. On the other header from the trigger input. Runs from VDD_SPI, which is 3.3 V on this board |
| Status LED | GPIO8 | J1 pin 9 | Free |
| 3.3 V / GND | | J1 pin 3 (3.3 V), pin 2 (GND); J2 pins 26–28 (GND) | Return the relay LED to a J2 GND pin, next to GPIO48 |
| LCD (ST7735S) | GPIO16/17/18/21 | on board | SPI2 bus |
| Ethernet (W5500) | GPIO10–14 | on board | SPI3 bus, interrupt on GPIO14. Unused with Wi-Fi: chip select held high |
| BOOT button (S1) | GPIO0 | on board | Hold 5 s to forget the Wi-Fi network |
| Wi-Fi / Bluetooth antenna | | IPEX (U.FL) connector ANT1 | Fit a 2.4 GHz antenna; there is no PCB antenna |
| LCD + W5500 reset, LCD backlight | GPIO15 | on board | Shared: reset once at boot, then held high |

These pins are also **already used** on this board, so leave them alone:

- GPIO33–38: SD card
- GPIO19/20: native USB
- GPIO43/44: CH340 serial
- GPIO26–32: flash and PSRAM
- GPIO0/3/45/46: strapping pins
- GPIO3–5: have 10 kΩ pull-ups on the board

### Step 1: Measure the torch-switch circuit

Unplug the torch's control plug and switch the welder on. Keep clear of the
welding output terminals, which may be live. Measure **DC volts and AC volts**
between the two torch-switch pins of the machine's socket.

- **Typical inverter:** a few volts up to about 24 V DC at a few mA. Any 60 V
  PhotoMOS listed above works.
- **AC, above about 40 V, or a machine that drives a contactor coil through the
  trigger** (common on older transformer machines): find the trigger current in
  the manual. Then pick a relay rated for at least 2× the voltage and current
  (for example the AQV214EH, 400 V), or use a reed or mechanical relay.

### Step 2: Wiring

```
 TRIGGER INPUT (foot switch, active-low)

   3V3 (J1-3) ──[4.7k]──┬──────────[1k]──────┬─── GPIO6 (J1-8)
                        │                     │
                  foot switch (NO)         [100nF]
                        │                     │
   GND (J1-2) ──────────┴─────────────────────┴─── GND


 TORCH OUTPUT (isolated)                ┊  WELDER (torch control socket)
                                        ┊
                      ┌─────────────┐   ┊
 GPIO48 (J2-23)─[330]─┤ LED+   OUT  ├───┼──── torch-switch pin A ─┐
                      │   PhotoMOS  │   ┊                          ├─ torch's own
 GND ─────────────────┤ LED-   OUT  ├───┼──── torch-switch pin B ─┘   trigger (parallel)
                      └─────────────┘   ┊
   ESP32 side (USB-powered)             ┊   never connect these two grounds


 STATUS LED (optional)   GPIO8 (J1-9) ──[1k]──►|── GND
```

- Wire the relay output **in parallel** with the torch's own trigger switch, so
  the hand trigger still works. A Y-adapter on the control plug keeps the welder
  unmodified.
- Keep the wires from the relay to the welder short and twisted, and route them
  away from the torch power cable.
- If the trigger comes from other equipment rather than a switch, isolate it
  with an optocoupler too.

### Step 3: Welder settings

| Setting | This welder | Why |
|---|---|---|
| Trigger mode | **2T** | 4T latches the arc on |
| Pre-flow | 0.4 s, same on the Setup page | The arc only strikes after pre-flow, so the pulse is pre-flow + arc time |
| Up-slope / down-slope | 0 | Gives constant spots. In 2T, down-slope runs *after* release and makes spots longer |
| Post-flow | 4 s, same on the Setup page | The unit needs it to know when a spot can be arc-only (see below) |
| Start / crater current | Off | Same reason as the slopes |
| Arc start | HF | Lift-arc needs a torch movement, which defeats the timer |

**If you change the pre-flow or post-flow on the welder, change them on the
Setup page too.** Otherwise the arc time comes out wrong.

**Re-triggering during post-flow:** most machines skip pre-flow when the torch
switch closes again during post-flow, and strike the arc at once. The unit
relies on that: a spot during post-flow, and every repeat in continuous mode,
closes the switch for the arc time only. Check it once on your welder: tap the
trigger while the bar shows **GAS ON**, and the arc should strike at once. If
your welder runs pre-flow again instead, those spots give
gas but no arc. In that case set `WELDER_SKIPS_PREFLOW_IN_POSTFLOW = false` in
`config.h`, and every pulse will be pre-flow + arc.

---

## Build and flash

**PlatformIO** (already set up for COM3), from this folder. PlatformIO is
installed at `%USERPROFILE%\.platformio\penv\Scripts\pio.exe`:

```bash
pio run -t upload
```

```bash
pio device monitor
```

**Arduino IDE:** install the *esp32 by Espressif Systems* board package (3.x).
Open `TigSpotWelder/TigSpotWelder.ino` and select **ESP32S3 Dev Module** with
**USB CDC On Boot: Disabled** and **Flash Size: 16MB**. In the Library Manager,
install **Adafruit ST7735 and ST7789 Library** and accept its dependencies.
Wi-Fi, Wi-Fi provisioning (BLE), Ethernet, WebServer, mDNS and Preferences
come with the board package. Upload
through COM3 and open the Serial Monitor at 115200 baud.

The board resets into the bootloader automatically through the CH340's DTR/RTS
lines. If an upload ever hangs at "Connecting...", hold **S1 (BOOT)**, tap
**S2 (RESET)**, then release S1.

Flashing new firmware keeps the saved weld settings.

## Configuration (`TigSpotWelder/config.h`)

Weld timing is set on the web Setup page. `config.h` holds the rest.

| Setting | Default | Meaning |
|---|---|---|
| `DEFAULT_ARC_MS` / `DEFAULT_PREFLOW_MS` / `DEFAULT_POSTFLOW_MS` / `DEFAULT_REPEAT_MS` | 300 / 400 / 4000 / 500 | Used until settings are first saved on the Setup page |
| `ARC_MIN_MS` / `ARC_MAX_MS` / `ARC_STEP_MS` | 10 / 1000 / 10 | Setup-page range for the weld pulse |
| `PREFLOW_*_MS`, `POSTFLOW_*_MS` | 0–5000 / 1300–30000, steps of 100 | Setup-page ranges for pre- and post-flow. The post-flow minimum must exceed `CONTINUOUS_HOLD_MS` + `POSTFLOW_MARGIN_MS` |
| `REPEAT_MIN_MS` / `REPEAT_MAX_MS` / `REPEAT_STEP_MS` | 100 / 5000 / 10 | Setup-page range for the repeat period. It is also capped below post-flow − `POSTFLOW_MARGIN_MS`, so every repeat is arc-only |
| `WELDER_SKIPS_PREFLOW_IN_POSTFLOW` | true | `true`: a pulse during post-flow is arc-only. `false`: every pulse is pre-flow + arc |
| `POSTFLOW_MARGIN_MS` | 200 | How uncertain the end of post-flow is. A press this close to it waits until post-flow has surely ended |
| `CONTINUOUS_HOLD_MS` | 1000 | Trigger still held this long after a spot's arc ends = continuous mode. The first repeat never starts earlier |
| `TORCH_MIN_OPEN_MS` | 100 | Shortest time the torch switch stays open between two pulses |
| `NET_MODE` | `WiFi` | `WiFi` (Bluetooth setup), `Ethernet` (W5500) or `Off` |
| `PIN_WIFI_RESET_BUTTON` / `WIFI_RESET_HOLD_MS` | 0 (BOOT) / 5000 | Hold this button this long to forget the Wi-Fi network; -1 = no button |
| `NET_HOSTNAME` | `tig-spot` | DHCP host name and `http://tig-spot.local/` |
| `PIN_TRIGGER_IN` / `PIN_TORCH_OUT` / `PIN_STATUS_LED` | 6 / 48 / 8 | GPIO numbers; `PIN_STATUS_LED = -1` means no LED |
| `TRIGGER_ACTIVE_LOW` | true | `true` fires on the falling edge (switch to GND); `false` fires on the rising edge |
| `TRIGGER_CONFIRM_MS` | 10 | How long the input must stay active after the edge. 0 fires on the raw edge (clean logic signals only) |
| `TRIGGER_RELEASE_MS` | 50 | How long the input must stay released to count as released (re-arms single mode, ends continuous mode) |
| `OUTPUT_ACTIVE_HIGH` | true | `true` means GPIO high closes the torch switch |
| `FAULT_MARGIN_MS` | 20 | The supervisor trips when the output stays closed longer than pulse + margin |
| `STARTUP_HOLDOFF_MS` | 1000 | The trigger is ignored for this long after power-up |
| `CLOCK_JUMP_LIMIT_MS` | 100 | A disagreement between the two clocks above this counts as a timer glitch and is corrected |
| `LCD_PANEL` | `BlackTab` | ST7735S variant. If red and blue are swapped or one edge shows noise, try `GreenTab`, then `RedTab` |
| `LCD_ROTATION` | 0 | Portrait; 2 turns it upside down |
| `LCD_INVERT` | false | Set to true if the colours look like a negative |
| `LCD_REFRESH_MS` | 5000 | How often the display re-sends its registers and repaints (EMI recovery) |

## Bench test (before connecting the welder)

1. Flash the board and open the serial monitor. You should see the loaded
   settings, the banner and `last reset: power-on`, or `reset pin` right after
   an upload. The display shows a grey **STARTING** bar for 1 s, then a green
   **ARMED** bar, and the uptime ticks every second. A status LED, if fitted,
   blinks slowly for 1 s and then stays on.
2. Set up Wi-Fi with the phone app (see *Wi-Fi setup over Bluetooth*). Within
   a few seconds of that, and after every later power-up, the log shows
   `Wi-Fi: web page at http://…`, and the LCD's bottom line shows the IP
   address. Open it in a browser.
3. Put a multimeter in continuity mode across the relay output. Without the
   relay fitted yet, measure GPIO48 (J2 pin 23) against GND in the DC volts
   range instead.
4. **Short GPIO6 to GND briefly.** You should see one 0.7 s pulse, and the log
   shows `Weld #1 at … s: torch switch closed 700.0x ms (pre-flow 400 + arc 300)`.
   The display and web page flash a red **WELDING** bar, then show a teal
   **GAS ON 4s** bar counting down. **LAST PULSE** shows the measured width.
5. **Short it again while GAS ON is showing.** You should get a 0.3 s pulse
   right away, and the log says `(arc 300, gas still on)`.
6. **Hold GPIO6 at GND for about 4 s.** You get one pulse. The bar shows yellow
   **HOLDING** for 1 s. Then the first repeat fires, and after that a 0.3 s pulse
   follows every 0.8 s (0.3 s arc + 0.5 s pause, blue **REPEAT** bar). Every
   repeat is logged as `[continuous] … (arc 300, gas still on)`. Release, and
   the log shows `Single mode: trigger released after N repeated arcs`.
7. **Hold the trigger while you press S2 (RESET).** No pulse should fire until
   you release and press again.
8. **Change the arc time or the repeat period on the Setup page** and save. The
   next pulse should change by the same amount.

## First welds

Start on scrap at low current. Begin with an arc time around 300 ms and adjust
it on the Setup page. After welding, check the counters on the Status page
(see *Diagnostics: HF interference*). Any resets or timer glitches mean HF
noise reached the ESP32.

## Troubleshooting

| Symptom | Fix |
|---|---|
| ESP32 resets when the arc starts, or the Status page counts timer glitches | Use a metal box, with the Wi-Fi antenna outside it and away from the torch lead. Add ferrite clamps on all cables. Keep the unit and its wiring away from the torch lead and the work clamp cable. Use a power bank or isolated USB supply, never a PC, and twisted pairs. Fit the RC filter and the optocoupler protection |
| A weld fires that you didn't trigger | Raise `TRIGGER_CONFIRM_MS` to 20–30. Use a stronger pull-up (2.2 kΩ) and shielded trigger cable |
| No arc at all | Check that the pre-flow on the Setup page matches the welder. If the welder's pre-flow is longer than the pulse, the arc never strikes |
| Spots longer than expected | Check that the welder is in 2T and down-slope is 0 |
| A spot during post-flow, or each repeat, gives gas but no arc | Your welder runs pre-flow again when re-triggered. Set `WELDER_SKIPS_PREFLOW_IN_POSTFLOW = false` in `config.h` |
| Some spots longer than others, right after post-flow ends | The welder's post-flow differs from the Setup page. Make them match, or raise `POSTFLOW_MARGIN_MS` |
| Continuous mode starts when you didn't want it | Release the trigger sooner: within 1 s after the arc ends. Or raise `CONTINUOUS_HOLD_MS` |
| LCD keeps showing `WiFi: <name>` | The board can't join that network. Check that the antenna is fitted and the router is in range. The log shows the reason, e.g. `NO_AP_FOUND` or `AUTH_FAIL`. To pick another network, hold BOOT for 5 s |
| Board doesn't appear in the app | It only advertises while no network is stored: hold BOOT for 5 s first. Check the antenna. The app lists only names starting with `PROV_` |
| LCD shows `WiFi: getting address` | Joined, but the router isn't handing out an address. Check that DHCP is on |
| LCD shows `LAN: no cable` (Ethernet mode) | Check the cable and the jack's link LEDs |
| `tig-spot.local` doesn't open | Use the IP address shown on the LCD. Some networks and older Windows versions don't resolve `.local` names |
| Crash record says `task wifi` (Wi-Fi driver crash) during HF | Interference corrupted the Wi-Fi driver's memory. Bond the antenna cable's shield to the metal box where it passes through (bulkhead SMA connector) and fit a ferrite on the cable inside. Filter the mains feed into the box. Test once with the antenna unplugged to see whether the radio path is the entry |
| Fast-blinking LED or **FAULT** bar | The supervisor forced the output off. The reason is on the LCD and the Status page. Note it, then reset the board |
| `E gpio: gpio_install_isr_service … already installed` at boot | Harmless. The trigger interrupt and other drivers share the GPIO interrupt service |
