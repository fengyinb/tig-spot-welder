#pragma once
#include <stdint.h>

enum class WelderState : uint8_t {
  Startup,      // power-up hold-off, trigger ignored
  WaitRelease,  // power-up: waiting for the trigger to be released
  Armed,        // single mode, ready: the next press fires a spot
  Confirming,   // edge seen, checking that it is a real press
  Pulsing,      // torch switch closed
  Holding,      // spot done, trigger still held: released before
                // CONTINUOUS_HOLD_MS = single mode, still held = continuous
  Repeating,    // continuous mode, pause between two arcs
  PostflowWait, // the welder's post-flow is about to end: waiting until it
                // surely has, then a full pre-flow + arc pulse follows
  Fault,        // output forced open, needs a reset
};

// Snapshot for the display and web page. Times are esp_timer microseconds
// since boot.
struct WelderStatus {
  WelderState state;
  bool        triggerActive;
  bool        continuous;      // continuous mode (else single)
  uint32_t    weldCount;       // pulses since power-up
  uint32_t    lastPulseUs;     // measured width of the last pulse (0 = none)
  int64_t     lastWeldAtUs;    // when the last pulse started
  bool        lastArcOnly;     // last pulse was fired during post-flow
  uint32_t    postflowLeftMs;  // how much longer a press gives an arc-only
                               // pulse (welder still in post-flow); 0 = not
};

// What the state bar shows on the LCD and the web page.
enum class BarKind : uint8_t {
  Starting, Armed, PostFlow, Release, Welding, Repeat, Wait, Fault
};
struct BarView {
  BarKind kind;
  char    text[16];  // e.g. "ARMED", "GAS ON 3s"
};

// Call once from setup(), after settingsBegin(): configures pins, timer,
// weld task and interrupt.
void spotWelderBegin();

// Call continuously from loop(): output supervisor and status LED.
void spotWelderPoll();

// Thread-safe snapshot of the welder state.
WelderStatus spotWelderStatus();

BarView     welderBarView(const WelderStatus& s);
const char* barKindName(BarKind k);  // "armed", "repeat", ... for the web

// Why the unit is in FAULT: a short form for the LCD ("PULSE TOO LONG")
// and the full text for the web page. "" while there is no fault.
const char* spotWelderFaultShort();
const char* spotWelderFaultDetail();

// Blocks new pulses and waits (up to timeoutMs) for a running one to end.
// Used around flash writes, which stall the CPU. Returns false on timeout.
// Every successful call must be followed by spotWelderResume().
bool spotWelderHoldOff(uint32_t timeoutMs);
void spotWelderResume();
