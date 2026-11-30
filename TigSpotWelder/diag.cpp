#include "diag.h"

#include <Arduino.h>
#include <stdio.h>

#include "config.h"
#include "esp_attr.h"
#include "esp_core_dump.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {

constexpr int64_t CLOCK_JUMP_LIMIT_US = int64_t(CLOCK_JUMP_LIMIT_MS) * 1000;
constexpr int64_t TICK_US             = 1000000 / configTICK_RATE_HZ;

int64_t            g_bootUs = 0;
esp_reset_reason_t g_reason = ESP_RST_UNKNOWN;
bool               g_fresh  = false;
char               g_crash[220] = "";

// RTC memory survives every reset except a power loss.
constexpr uint32_t       MAGIC = 0x54494732;  // "TIG2"
RTC_NOINIT_ATTR uint32_t s_magic;
RTC_NOINIT_ATTR uint32_t s_crashes;
RTC_NOINIT_ATTR uint32_t s_watchdogs;
RTC_NOINIT_ATTR uint32_t s_brownouts;
RTC_NOINIT_ATTR uint32_t s_glitches;

// Self-checking clock state, under s_clockMux.
portMUX_TYPE     s_clockMux     = portMUX_INITIALIZER_UNLOCKED;
bool             s_clockStarted = false;
int64_t          s_lastRaw      = 0;  // esp_timer at the previous call
TickType_t       s_lastTick     = 0;  // tick count at the previous call
int64_t          s_offset       = 0;  // sum of all jumps cancelled out
int64_t          s_lastJumpUs   = 0;
int64_t          s_lastJumpAtUs = -1;

esp_core_dump_summary_t g_summary;  // ~300 bytes: keep it off the stack

void readCrashRecord() {
  if (esp_core_dump_image_check() != ESP_OK ||
      esp_core_dump_get_summary(&g_summary) != ESP_OK) {
    return;  // no (valid) record
  }
  const esp_core_dump_summary_t& s = g_summary;
  int n = snprintf(g_crash, sizeof g_crash,
                   "task %.16s, cause %lu at 0x%08lx (addr 0x%08lx), "
                   "backtrace",
                   s.exc_task, static_cast<unsigned long>(s.ex_info.exc_cause),
                   static_cast<unsigned long>(s.exc_pc),
                   static_cast<unsigned long>(s.ex_info.exc_vaddr));
  for (uint32_t i = 0; i < s.exc_bt_info.depth && i < 16 && n > 0 &&
                       n < static_cast<int>(sizeof g_crash);
       ++i) {
    n += snprintf(g_crash + n, sizeof g_crash - n, " 0x%08lx",
                  static_cast<unsigned long>(s.exc_bt_info.bt[i]));
  }
  if (s.exc_bt_info.corrupted && n > 0 &&
      n < static_cast<int>(sizeof g_crash)) {
    snprintf(g_crash + n, sizeof g_crash - n, " (corrupted)");
  }
  // A panic or watchdog panic writes the record; a brown-out does not.
  g_fresh = g_reason == ESP_RST_PANIC || g_reason == ESP_RST_INT_WDT ||
            g_reason == ESP_RST_TASK_WDT;
}

}  // namespace

int64_t clockNowUs() {
  const bool inIsr = xPortInIsrContext();
  portENTER_CRITICAL_SAFE(&s_clockMux);
  const int64_t    raw  = esp_timer_get_time();
  const TickType_t tick = inIsr ? xTaskGetTickCountFromISR()
                                : xTaskGetTickCount();
  if (s_clockStarted) {
    // Both clocks must have moved by the same amount since the last call
    // (to within a tick). If not, esp_timer has jumped: cancel the jump.
    const int64_t dRaw  = raw - s_lastRaw;
    const int64_t dTick = int64_t(TickType_t(tick - s_lastTick)) * TICK_US;
    const int64_t jump  = dRaw - dTick;
    if (jump > CLOCK_JUMP_LIMIT_US || jump < -CLOCK_JUMP_LIMIT_US) {
      s_offset += jump;
      s_lastJumpUs   = jump;
      s_lastJumpAtUs = raw - s_offset - g_bootUs;
      ++s_glitches;
    }
  }
  s_lastRaw      = raw;
  s_lastTick     = tick;
  s_clockStarted = true;
  const int64_t now = raw - s_offset;
  portEXIT_CRITICAL_SAFE(&s_clockMux);
  return now;
}

void diagBegin() {
  const int64_t raw = esp_timer_get_time();
  g_bootUs = clockNowUs();
  g_reason = esp_reset_reason();
  if (s_magic != MAGIC || g_reason == ESP_RST_POWERON) {
    s_magic     = MAGIC;
    s_crashes   = 0;
    s_watchdogs = 0;
    s_brownouts = 0;
    s_glitches  = 0;
  }
  switch (g_reason) {
    case ESP_RST_PANIC:    ++s_crashes;   break;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      ++s_watchdogs; break;
    case ESP_RST_BROWNOUT: ++s_brownouts; break;
    default:               break;
  }
  readCrashRecord();

  Serial.printf(
      "\nBoot: last reset %s. Since power-on: %lu crash, %lu watchdog, "
      "%lu brown-out resets, %lu timer glitches. Timer at %.3f s\n",
      diagResetReason(), static_cast<unsigned long>(s_crashes),
      static_cast<unsigned long>(s_watchdogs),
      static_cast<unsigned long>(s_brownouts),
      static_cast<unsigned long>(s_glitches), raw / 1e6);
  if (g_crash[0] != '\0') {
    Serial.printf("%s crash record: %s\n", g_fresh ? "This" : "Older",
                  g_crash);
  }
  const MemoryInfo mem = diagMemory();
  // This build never starts the board's PSRAM chip (the Arduino core for
  // this board configuration has PSRAM support compiled out), so all
  // memory, Wi-Fi buffers included, is the chip's internal RAM.
  Serial.printf("Memory: internal RAM %lu KB free; PSRAM %s\n",
                static_cast<unsigned long>(mem.freeKb),
                mem.psramKb > 0 ? "in use" : "not used");
}

MemoryInfo diagMemory() {
  MemoryInfo m;
  m.freeKb   = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024;
  m.lowestKb = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024;
  m.psramKb  = heap_caps_get_total_size(MALLOC_CAP_SPIRAM) / 1024;
  return m;
}

void diagPoll() {
  static uint32_t reported = s_glitches;
  (void)clockNowUs();  // keeps checking the clock even when nothing runs
  const uint32_t glitches = s_glitches;
  if (glitches != reported) {
    reported = glitches;
    portENTER_CRITICAL(&s_clockMux);
    const int64_t jump = s_lastJumpUs;
    portEXIT_CRITICAL(&s_clockMux);
    Serial.printf("Timer glitch: the hardware timer jumped %+.1f ms and was "
                  "corrected (%lu since power-on) - suspect HF interference\n",
                  jump / 1000.0, static_cast<unsigned long>(glitches));
  }
}

int64_t uptimeUs() {
  return clockNowUs() - g_bootUs;
}

int64_t diagBootUs() {
  return g_bootUs;
}

const char* diagResetReason() {
  switch (g_reason) {
    case ESP_RST_POWERON:   return "power-on";
    case ESP_RST_EXT:       return "reset pin";
    case ESP_RST_SW:        return "software";
    case ESP_RST_PANIC:     return "CRASH";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:       return "WATCHDOG";
    case ESP_RST_BROWNOUT:  return "BROWN-OUT";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    default:                return "other";
  }
}

bool diagResetWasCrash() {
  switch (g_reason) {
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
    case ESP_RST_BROWNOUT:
      return true;
    default:
      return false;
  }
}

ResetCounts diagResetCounts() {
  return {s_crashes, s_watchdogs, s_brownouts};
}

uint32_t diagTimerGlitches() {
  return s_glitches;
}

int64_t diagLastGlitchUs() {
  portENTER_CRITICAL(&s_clockMux);
  const int64_t v = s_lastJumpUs;
  portEXIT_CRITICAL(&s_clockMux);
  return v;
}

int64_t diagLastGlitchAtUs() {
  portENTER_CRITICAL(&s_clockMux);
  const int64_t v = s_lastJumpAtUs;
  portEXIT_CRITICAL(&s_clockMux);
  return v;
}

const char* diagCrashSummary() {
  return g_crash;
}

bool diagCrashIsFresh() {
  return g_fresh;
}
