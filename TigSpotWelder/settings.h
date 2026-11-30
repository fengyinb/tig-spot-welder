#pragma once
#include <stdint.h>

#include "config.h"

// Weld timing, editable on the web Setup page and kept in flash (NVS).
struct WeldSettings {
  uint32_t preflowMs;   // must match the welder's pre-flow
  uint32_t postflowMs;  // must match the welder's post-flow
  uint32_t arcMs;       // wanted arc-on time per spot
  uint32_t repeatMs;    // continuous mode: torch switch open between arcs
};

// How long the torch switch is held closed for a spot from cold (gas off):
// pre-flow, then the arc. During post-flow a spot is the arc time only
// (see WELDER_SKIPS_PREFLOW_IN_POSTFLOW).
inline uint32_t pulseWidthMs(const WeldSettings& s) {
  return s.preflowMs + s.arcMs;
}

// Longest repeat period for a given post-flow. In continuous mode the next
// arc must start while the welder's post-flow is still running, so that it
// is arc only: strictly before post-flow - POSTFLOW_MARGIN_MS, on the
// REPEAT_STEP_MS grid, and never above REPEAT_MAX_MS. 0 = no valid value.
constexpr uint32_t repeatMaxMs(uint32_t postflowMs) {
  if (!WELDER_SKIPS_PREFLOW_IN_POSTFLOW) {
    return REPEAT_MAX_MS;  // every pulse has pre-flow anyway
  }
  const uint32_t limit =
      postflowMs > POSTFLOW_MARGIN_MS ? postflowMs - POSTFLOW_MARGIN_MS : 0;
  if (limit <= REPEAT_MIN_MS) {
    return 0;
  }
  const uint32_t v = REPEAT_MIN_MS + (limit - 1 - REPEAT_MIN_MS) /
                                         REPEAT_STEP_MS * REPEAT_STEP_MS;
  return v < REPEAT_MAX_MS ? v : REPEAT_MAX_MS;
}
static_assert(repeatMaxMs(POSTFLOW_MIN_MS) >= REPEAT_MIN_MS,
              "POSTFLOW_MIN_MS leaves no valid repeat period");
static_assert(DEFAULT_REPEAT_MS <= repeatMaxMs(DEFAULT_POSTFLOW_MS),
              "DEFAULT_REPEAT_MS is too long for DEFAULT_POSTFLOW_MS");

// Loads the settings from flash, falling back to the DEFAULT_* values in
// config.h for anything not stored or invalid. Call first in setup().
void settingsBegin();

// Thread-safe copy of the active settings.
WeldSettings settingsGet();

// Returns nullptr if the settings are within the Setup-page ranges,
// otherwise a message for the user.
const char* settingsValidate(const WeldSettings& s);

// Validates, saves to flash and applies the settings from the next pulse on.
// Returns nullptr on success, otherwise a message for the user.
// Call from one task only (the web server).
const char* settingsUpdate(const WeldSettings& s);
