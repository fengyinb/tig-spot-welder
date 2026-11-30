// =========================================================================
//  TIG spot-weld timer - build-time configuration
//  Board: ESP32-S3 main board V1 (doc/主板原理图ESP32_S3_V1.pdf)
//
//  Pre-flow, post-flow, arc time and the repeat period are set on the web
//  Setup page and kept in flash. The DEFAULT_* values below are only used
//  until the first save.
// =========================================================================
#pragma once
#include <stdint.h>

// ---------------------------------------------------------------- Pins ---
// On this board the LCD uses GPIO15-18/21, the W5500 uses GPIO10-15, the
// SD card uses GPIO33-38, native USB uses GPIO19/20, and the CH340 serial
// port uses GPIO43/44. GPIO0/3/45/46 are strapping pins, and GPIO3-5 have
// 10k pull-ups on the board. A pull-up on the torch output would close the
// relay during reset, so those pins must never be used for it.
// GPIO6/8 (header J1) and GPIO48 (header J2) are free. The torch output is
// on the other header, away from the trigger input's wiring.
// GPIO47/48 run from the VDD_SPI rail. That is 3.3 V on this board (it
// also feeds the 3.3 V flash), so GPIO48 drives the same 3.3 V as the rest.
constexpr int PIN_TRIGGER_IN = 6;   // J1 pin 8  - foot switch to GND
constexpr int PIN_TORCH_OUT  = 48;  // J2 pin 23 - optocoupler / relay LED
constexpr int PIN_STATUS_LED = 8;   // J1 pin 9  - optional LED + 1k to GND
                                    //             (the board has no user LED)
                                    //             -1 = not used

// GPIO15 is the reset line of BOTH the LCD and the W5500, and it also
// switches the LCD backlight (Q3, high = on). setup() pulses it once and
// then holds it high. The LCD and Ethernet drivers never touch it, because
// resetting one chip would also reset the other.
constexpr int PIN_SHARED_RST = 15;

// ------------------------------------------------------------- Display ---
// On-board 1.77" TFT LCD1: ST7735S, 128 x 160 (schematic sheet 2).
constexpr int LCD_PIN_CS   = 21;
constexpr int LCD_PIN_DC   = 16;
constexpr int LCD_PIN_MOSI = 17;
constexpr int LCD_PIN_SCLK = 18;

// ST7735S panels come in several variants. If red and blue are swapped,
// or there is a stripe of noise along one edge, try GreenTab, then RedTab.
enum class LcdPanel : uint8_t { BlackTab, GreenTab, RedTab };
constexpr LcdPanel LCD_PANEL = LcdPanel::BlackTab;
constexpr uint8_t  LCD_ROTATION = 0;   // portrait; 2 = upside down
constexpr bool     LCD_INVERT   = false;  // true if colours look negative
constexpr uint32_t LCD_SPI_HZ   = 10000000;  // slow on purpose: EMI margin

// HF arc starts can scramble the LCD controller. At this interval the
// display re-sends its key registers and repaints all text.
constexpr uint32_t LCD_REFRESH_MS = 5000;

// ------------------------------------------------------------- Network ---
//   WiFi     : Wi-Fi station, address from DHCP. The router's name and
//              password are set once over Bluetooth LE with the "ESP BLE
//              Provisioning" phone app (README). Bluetooth runs only until
//              that is done.
//   Ethernet : the on-board W5500, address from DHCP.
//   Off      : no network and no web pages.
enum class NetMode : uint8_t { Off, Ethernet, WiFi };
constexpr NetMode NET_MODE = NetMode::WiFi;

// Wi-Fi: holding the BOOT button (S1, GPIO0) this long forgets the stored
// network. Releasing it then restarts the board into Bluetooth setup.
// -1 = no button.
constexpr int      PIN_WIFI_RESET_BUTTON = 0;
constexpr uint32_t WIFI_RESET_HOLD_MS    = 5000;

// On-board W5500 (schematic sheet 3). It runs on its own SPI bus (SPI3),
// so it never shares a bus with the LCD (SPI2). When Ethernet is not used,
// its chip select is held high so the chip ignores the bus.
constexpr int ETH_PIN_CS   = 10;
constexpr int ETH_PIN_MOSI = 11;
constexpr int ETH_PIN_SCLK = 12;
constexpr int ETH_PIN_MISO = 13;
constexpr int ETH_PIN_INT  = 14;

// DHCP host name. The web pages are also at http://tig-spot.local/
constexpr const char* NET_HOSTNAME = "tig-spot";

// ------------------------------------------------------- Weld settings ---
// Factory defaults, used until settings are saved on the web Setup page.
// Pre-flow and post-flow must match the welder's front panel (2T mode,
// slopes = 0). The timer cannot change the welder; it needs these values
// to time the arc.
constexpr uint32_t DEFAULT_PREFLOW_MS  = 400;
constexpr uint32_t DEFAULT_POSTFLOW_MS = 4000;
constexpr uint32_t DEFAULT_ARC_MS      = 300;  // arc-on time per spot
constexpr uint32_t DEFAULT_REPEAT_MS   = 500;  // continuous mode: pause
                                               // between two arcs

// Ranges allowed on the Setup page: min, max, step.
constexpr uint32_t ARC_MIN_MS      = 10;
constexpr uint32_t ARC_MAX_MS      = 1000;
constexpr uint32_t ARC_STEP_MS     = 10;
constexpr uint32_t PREFLOW_MIN_MS  = 0;
constexpr uint32_t PREFLOW_MAX_MS  = 5000;
constexpr uint32_t PREFLOW_STEP_MS = 100;
// Post-flow must outlast the 1 s hold that starts continuous mode (plus the
// margin below), so even the first repeated arc starts with the gas on.
constexpr uint32_t POSTFLOW_MIN_MS  = 1300;
constexpr uint32_t POSTFLOW_MAX_MS  = 30000;
constexpr uint32_t POSTFLOW_STEP_MS = 100;
// The repeat period is also capped below post-flow - POSTFLOW_MARGIN_MS,
// so that every repeated arc starts while the gas is still on and is arc
// only (see repeatMaxMs() in settings.h).
constexpr uint32_t REPEAT_MIN_MS  = 100;
constexpr uint32_t REPEAT_MAX_MS  = 5000;
constexpr uint32_t REPEAT_STEP_MS = 10;

// ---------------------------------------------- Post-flow and repeating ---
// From cold, the torch switch stays closed for pre-flow + arc time, because
// the welder only strikes the arc after pre-flow ends.
//
// While the welder is still in post-flow the gas is already flowing, and
// most TIG welders then strike the arc at once when the torch switch closes
// again. A spot fired during post-flow therefore closes the switch for the
// arc time only.
//   true : the welder skips pre-flow when re-triggered during post-flow
//   false: it runs pre-flow again, so every pulse is pre-flow + arc
constexpr bool WELDER_SKIPS_PREFLOW_IN_POSTFLOW = true;

// The welder's post-flow timer and this unit's estimate of it are never
// exactly equal. Close to the end of post-flow it is unclear whether the
// welder would run pre-flow again, so a trigger from POSTFLOW_MARGIN_MS
// before the estimated end until POSTFLOW_MARGIN_MS after it waits until
// post-flow has surely ended and then fires a full pre-flow + arc pulse.
// That way a spot never gets a pre-flow's worth of extra arc.
constexpr uint32_t POSTFLOW_MARGIN_MS = 200;

// Continuous mode: if the trigger is still held this long after a spot's
// arc has ended, the unit keeps firing arcs until the trigger is released.
// Each arc starts one repeat period after the previous one ended, but the
// first one not before this hold time is over.
constexpr uint32_t CONTINUOUS_HOLD_MS = 1000;

// The torch switch always stays open at least this long between two
// pulses, so the welder is sure to see it open.
constexpr uint32_t TORCH_MIN_OPEN_MS = 100;

// -------------------------------------------------------- Trigger input ---
// true : switch pulls the pin to GND, the FALLING edge fires (recommended)
// false: active-high source, the RISING edge fires
constexpr bool TRIGGER_ACTIVE_LOW = true;

// Enable the internal pull-up (active-low) or pull-down (active-high).
// It is weak (~45 k): still fit the external 4.7 k shown in README.md.
constexpr bool TRIGGER_INTERNAL_PULL = true;

// After the edge, the input must stay active for this long before the
// pulse fires. Rides out contact bounce and rejects HF/EMI spikes.
// It adds this much latency. 0 = fire on the raw edge (only for clean,
// isolated logic signals - never for a plain switch near a TIG welder).
constexpr uint32_t TRIGGER_CONFIRM_MS = 10;

// If the input has not settled active within this time, the edge is noise.
constexpr uint32_t TRIGGER_CONFIRM_TIMEOUT_MS = 100;

// The input must be released for this long to count as released: that
// re-arms single mode and ends continuous mode. A short press gives exactly
// one spot; only holding past CONTINUOUS_HOLD_MS repeats.
constexpr uint32_t TRIGGER_RELEASE_MS = 50;

// -------------------------------------------------------------- Output ---
// true: GPIO high = torch switch closed (PhotoMOS LED from GPIO to GND).
constexpr bool OUTPUT_ACTIVE_HIGH = true;

// -------------------------------------------------------------- Safety ---
// Independent supervisor: if the output is ever closed longer than the
// pulse in progress + FAULT_MARGIN_MS, it is forced open and the unit
// latches a fault (FAULT on the LCD and web page) until reset.
constexpr uint32_t FAULT_MARGIN_MS = 20;

// The trigger is ignored for this long after power-up or reset.
constexpr uint32_t STARTUP_HOLDOFF_MS = 1000;

// HF interference can flip bits in the chip's microsecond timer. Weld
// timing checks it against a second counter on every reading; a mismatch
// above this is counted as a timer glitch and corrected (diag.h).
// Must be well above normal scheduling jitter (a few ms).
constexpr uint32_t CLOCK_JUMP_LIMIT_MS = 100;
// ------------------------------------------------------- Sanity checks ---
constexpr bool inRange(uint32_t v, uint32_t lo, uint32_t hi, uint32_t step) {
  return v >= lo && v <= hi && (v - lo) % step == 0;
}
static_assert(ARC_STEP_MS > 0 && PREFLOW_STEP_MS > 0 &&
                  POSTFLOW_STEP_MS > 0 && REPEAT_STEP_MS > 0,
              "steps must be > 0");
static_assert(inRange(DEFAULT_REPEAT_MS, REPEAT_MIN_MS, REPEAT_MAX_MS,
                      REPEAT_STEP_MS),
              "DEFAULT_REPEAT_MS is outside the Setup-page range");
static_assert(REPEAT_MIN_MS >= TORCH_MIN_OPEN_MS,
              "the repeat pause must not be shorter than TORCH_MIN_OPEN_MS");
static_assert(CONTINUOUS_HOLD_MS > TRIGGER_RELEASE_MS,
              "CONTINUOUS_HOLD_MS must be longer than TRIGGER_RELEASE_MS");
static_assert(!WELDER_SKIPS_PREFLOW_IN_POSTFLOW ||
                  POSTFLOW_MIN_MS > CONTINUOUS_HOLD_MS + POSTFLOW_MARGIN_MS,
              "POSTFLOW_MIN_MS too short: the first repeated arc would start "
              "after post-flow");
static_assert(inRange(DEFAULT_ARC_MS, ARC_MIN_MS, ARC_MAX_MS, ARC_STEP_MS),
              "DEFAULT_ARC_MS is outside the Setup-page range");
static_assert(inRange(DEFAULT_PREFLOW_MS, PREFLOW_MIN_MS, PREFLOW_MAX_MS,
                      PREFLOW_STEP_MS),
              "DEFAULT_PREFLOW_MS is outside the Setup-page range");
static_assert(inRange(DEFAULT_POSTFLOW_MS, POSTFLOW_MIN_MS, POSTFLOW_MAX_MS,
                      POSTFLOW_STEP_MS),
              "DEFAULT_POSTFLOW_MS is outside the Setup-page range");
static_assert(ARC_MIN_MS >= 1 && PREFLOW_MAX_MS + ARC_MAX_MS <= 10000,
              "pulse range out of bounds");
static_assert(TRIGGER_CONFIRM_MS == 0 ||
                  TRIGGER_CONFIRM_MS < TRIGGER_CONFIRM_TIMEOUT_MS,
              "TRIGGER_CONFIRM_MS must be shorter than its timeout");
static_assert(FAULT_MARGIN_MS >= 5, "FAULT_MARGIN_MS too small");
static_assert(PIN_TRIGGER_IN != PIN_TORCH_OUT, "trigger and output pins clash");
static_assert(PIN_TORCH_OUT != 0 && PIN_TORCH_OUT != 3 &&
                  PIN_TORCH_OUT != 4 && PIN_TORCH_OUT != 5 &&
                  PIN_TORCH_OUT != 45 && PIN_TORCH_OUT != 46,
              "torch output on a strapping / pulled-up pin of this board");
static_assert(PIN_TORCH_OUT < 10 || PIN_TORCH_OUT > 18,
              "torch output on an LCD / Ethernet pin");
