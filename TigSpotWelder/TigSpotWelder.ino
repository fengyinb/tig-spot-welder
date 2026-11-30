// TIG spot-weld timer for ESP32-S3.
//   config.h        build-time settings and pins
//   diag.cpp        reset reason, crash record, uptime
//   settings.cpp    pre-flow / post-flow / arc time, kept in flash
//   spot_welder.cpp weld logic (trigger -> timed torch-switch pulse)
//   display.cpp     on-board ST7735S LCD
//   lan.cpp         Wi-Fi with Bluetooth setup, or W5500 Ethernet (DHCP)
//   web.cpp         web status and setup pages
// Wiring/setup: README.md
#include <Arduino.h>

#include "config.h"
#include "diag.h"
#include "display.h"
#include "lan.h"
#include "settings.h"
#include "spot_welder.h"
#include "web.h"

void setup() {
  Serial.begin(115200);
  diagBegin();        // reset reason, crash record, uptime reference
  settingsBegin();    // weld settings from flash (or defaults)
  spotWelderBegin();  // torch output to its safe state, weld task running

  // GPIO15 resets BOTH the LCD and the W5500 and also switches the LCD
  // backlight. Reset both chips once here, then keep it high for good.
  pinMode(PIN_SHARED_RST, OUTPUT);
  digitalWrite(PIN_SHARED_RST, LOW);
  delay(10);
  digitalWrite(PIN_SHARED_RST, HIGH);
  delay(150);  // LCD needs 120 ms after reset; the W5500 is ready sooner

  displayBegin();
  networkBegin();
  webBegin();
}

void loop() {
  diagPoll();  // first: catches a timer glitch before anything else looks
  spotWelderPoll();
  networkPoll();
  delay(1);
}
