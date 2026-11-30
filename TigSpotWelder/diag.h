#pragma once
#include <stddef.h>
#include <stdint.h>

// Diagnostics and a self-checking clock.
//
// HF interference from the welder has been seen to flip bits in the
// ESP32-S3's microsecond timer (esp_timer), making time jump by hours.
// clockNowUs() checks that timer against the FreeRTOS tick count, which is
// kept by a separate counter, on every call. A disagreement of more than
// CLOCK_JUMP_LIMIT_MS is a "timer glitch": it is counted and cancelled out,
// so weld timing carries on as if it never happened.
//
// The counters (resets by type, timer glitches) survive every reset except
// a power loss, so they show how much interference got in since power-on.

// Call in setup() right after Serial.begin().
void diagBegin();

// Call continuously from loop(): keeps the clock checked while idle and
// logs glitches.
void diagPoll();

// Microseconds, corrected for timer glitches. Use instead of
// esp_timer_get_time() and millis() for all weld timing. ISR-safe.
int64_t clockNowUs();

// Microseconds since this boot (on the corrected clock).
int64_t uptimeUs();

// clockNowUs() at boot, to turn stored timestamps into uptime.
int64_t diagBootUs();

const char* diagResetReason();  // "power-on", "CRASH", "WATCHDOG", ...
bool        diagResetWasCrash();

// Resets since the last power-on, by type.
struct ResetCounts {
  uint32_t crashes;     // panics
  uint32_t watchdogs;   // interrupt / task / RTC watchdog
  uint32_t brownouts;
};
ResetCounts diagResetCounts();

// Internal RAM, and how much PSRAM is in the memory pool (0 = not used,
// which is the case for this build).
struct MemoryInfo {
  uint32_t freeKb;    // internal RAM free now
  uint32_t lowestKb;  // lowest it has been since boot
  uint32_t psramKb;
};
MemoryInfo diagMemory();

uint32_t diagTimerGlitches();     // since the last power-on
int64_t  diagLastGlitchUs();      // size of the last jump (+ = forward)
int64_t  diagLastGlitchAtUs();    // uptime when it was caught, -1 = none
                                  // since this boot

// One line from the crash record kept in flash, e.g.
// "task weld, cause 28 at 0x42001234, backtrace 0x... 0x...", or "" if
// there is none. diagCrashIsFresh(): it was written by the crash that
// caused this boot (otherwise it is older).
const char* diagCrashSummary();
bool        diagCrashIsFresh();
