#include "settings.h"

#include <Arduino.h>
#include <Preferences.h>
#include <stdio.h>

#include "spot_welder.h"

namespace {

constexpr WeldSettings DEFAULTS = {DEFAULT_PREFLOW_MS, DEFAULT_POSTFLOW_MS,
                                   DEFAULT_ARC_MS, DEFAULT_REPEAT_MS};

portMUX_TYPE g_mux       = portMUX_INITIALIZER_UNLOCKED;
WeldSettings g_current   = DEFAULTS;
Preferences  g_prefs;
bool         g_prefsOpen = false;

char g_error[160];  // message buffer; only the web task calls the setters

const char* checkRange(const char* what, uint32_t v, uint32_t lo, uint32_t hi,
                       uint32_t step) {
  if (inRange(v, lo, hi, step)) {
    return nullptr;
  }
  snprintf(g_error, sizeof g_error, "%s must be %lu-%lu ms in %lu ms steps",
           what, static_cast<unsigned long>(lo),
           static_cast<unsigned long>(hi), static_cast<unsigned long>(step));
  return g_error;
}

bool sameSettings(const WeldSettings& a, const WeldSettings& b) {
  return a.preflowMs == b.preflowMs && a.postflowMs == b.postflowMs &&
         a.arcMs == b.arcMs && a.repeatMs == b.repeatMs;
}

void logSettings(const char* prefix, const WeldSettings& s) {
  Serial.printf(
      "%s pre-flow %lu ms, post-flow %lu ms, arc %lu ms, repeat %lu ms -> "
      "pulse %lu ms\n",
      prefix, static_cast<unsigned long>(s.preflowMs),
      static_cast<unsigned long>(s.postflowMs),
      static_cast<unsigned long>(s.arcMs),
      static_cast<unsigned long>(s.repeatMs),
      static_cast<unsigned long>(pulseWidthMs(s)));
}

}  // namespace

void settingsBegin() {
  WeldSettings s = DEFAULTS;
  g_prefsOpen    = g_prefs.begin("weld", false);
  if (g_prefsOpen) {
    s.preflowMs  = g_prefs.getUInt("pre", s.preflowMs);
    s.postflowMs = g_prefs.getUInt("post", s.postflowMs);
    s.arcMs      = g_prefs.getUInt("arc", s.arcMs);
    s.repeatMs   = g_prefs.getUInt("rep", s.repeatMs);  // absent if saved
                                                        // by older firmware
  } else {
    Serial.println("Settings: flash storage unavailable, using defaults");
  }
  if (settingsValidate(s) != nullptr) {
    Serial.println("Settings: stored values invalid, using defaults");
    s = DEFAULTS;
  }
  portENTER_CRITICAL(&g_mux);
  g_current = s;
  portEXIT_CRITICAL(&g_mux);
  logSettings("Settings:", s);
}

WeldSettings settingsGet() {
  portENTER_CRITICAL(&g_mux);
  const WeldSettings s = g_current;
  portEXIT_CRITICAL(&g_mux);
  return s;
}

const char* settingsValidate(const WeldSettings& s) {
  if (const char* e = checkRange("Arc time", s.arcMs, ARC_MIN_MS, ARC_MAX_MS,
                                 ARC_STEP_MS)) {
    return e;
  }
  if (const char* e = checkRange("Pre-flow", s.preflowMs, PREFLOW_MIN_MS,
                                 PREFLOW_MAX_MS, PREFLOW_STEP_MS)) {
    return e;
  }
  if (const char* e = checkRange("Post-flow", s.postflowMs, POSTFLOW_MIN_MS,
                                 POSTFLOW_MAX_MS, POSTFLOW_STEP_MS)) {
    return e;
  }
  if (const char* e = checkRange("Repeat period", s.repeatMs, REPEAT_MIN_MS,
                                 REPEAT_MAX_MS, REPEAT_STEP_MS)) {
    return e;
  }
  const uint32_t maxRepeat = repeatMaxMs(s.postflowMs);
  if (s.repeatMs > maxRepeat) {
    snprintf(g_error, sizeof g_error,
             "Repeat period must be at most %lu ms with a %lu.%lu s "
             "post-flow, so every repeat starts while the gas is still on",
             static_cast<unsigned long>(maxRepeat),
             static_cast<unsigned long>(s.postflowMs / 1000),
             static_cast<unsigned long>(s.postflowMs % 1000 / 100));
    return g_error;
  }
  return nullptr;
}

const char* settingsUpdate(const WeldSettings& s) {
  if (const char* e = settingsValidate(s)) {
    return e;
  }
  if (sameSettings(s, settingsGet())) {
    return nullptr;  // nothing to write
  }
  if (!g_prefsOpen) {
    return "Settings storage is unavailable";
  }

  // A flash write stalls both CPU cores for a few milliseconds. That must
  // never happen during a weld pulse, so hold off new pulses and wait for a
  // running one to finish first. A pulse due meanwhile (a trigger press, or
  // the next arc in continuous mode) just waits those few milliseconds.
  if (!spotWelderHoldOff(PREFLOW_MAX_MS + ARC_MAX_MS + 500)) {
    return "Welder is busy - try again";
  }
  const bool saved = g_prefs.putUInt("pre", s.preflowMs) == sizeof(uint32_t) &&
                     g_prefs.putUInt("post", s.postflowMs) == sizeof(uint32_t) &&
                     g_prefs.putUInt("arc", s.arcMs) == sizeof(uint32_t) &&
                     g_prefs.putUInt("rep", s.repeatMs) == sizeof(uint32_t);
  portENTER_CRITICAL(&g_mux);
  g_current = s;
  portEXIT_CRITICAL(&g_mux);
  spotWelderResume();

  logSettings(saved ? "Settings saved:" : "Settings applied (NOT saved):", s);
  return saved ? nullptr : "Applied, but saving to flash failed";
}
