// TIG spot-weld timer - closes the welder's torch-switch input for exactly
// timed pulses. See README.md for wiring and settings.
//
// Single mode: one trigger press = one spot.
//   * From cold the torch switch closes for pre-flow + arc time, because the
//     welder strikes the arc only after its pre-flow.
//   * While the welder is still in post-flow the gas is already on and the
//     welder strikes at once, so a press then closes the switch for the arc
//     time only (WELDER_SKIPS_PREFLOW_IN_POSTFLOW).
//   * Releasing the trigger before CONTINUOUS_HOLD_MS has passed since the
//     arc ended keeps single mode: the next press fires the next spot.
//
// Continuous mode: the trigger is still held CONTINUOUS_HOLD_MS after the
// arc ended. Then each arc starts one repeat period after the previous arc
// ended (the first not before the hold is over) until the trigger is
// released, which returns to single mode. An arc that has started always
// runs its full time. The repeat period is kept shorter than the post-flow
// (repeatMaxMs()), so every repeat starts with the gas on and is arc only.
//
//  trigger ---+                                               +--------
//  (active-low)|______________________________________________|
//  torch   ____+---------+____________________+---+_______+---+________
//              :pre : arc:<----- hold ------->:arc:<pause>:arc:
//              :  single mode                 : continuous    :  single
//          (pause = repeat period; shown shorter than the hold)
//
//  * The press is caught by a GPIO interrupt and confirmed in a task, which
//    rides out contact bounce and rejects HF/EMI spikes.
//  * Each pulse is ended by a hardware timer interrupt (gptimer, 1 us
//    resolution), so its width does not depend on how long the trigger is
//    held, and Wi-Fi or other tasks cannot delay it.
//  * Settings can change at any time (web Setup page). Each pulse takes a
//    snapshot when it starts, so a pulse in progress is never affected.
//  * An independent supervisor forces the output open and latches a fault if
//    it is ever closed longer than the pulse + FAULT_MARGIN_MS.
//  * If the ESP32 resets or loses power, the output pin floats and the
//    relay opens: the failure direction is always "torch switch open".

#include "spot_welder.h"

#include <Arduino.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/gptimer.h"
#include "esp_system.h"
#include "esp_timer.h"

#include "config.h"
#include "diag.h"
#include "settings.h"

namespace {

using State = WelderState;

constexpr int64_t FAULT_MARGIN_US    = int64_t(FAULT_MARGIN_MS) * 1000;
constexpr int64_t RELEASE_US         = int64_t(TRIGGER_RELEASE_MS) * 1000;
constexpr int64_t HOLD_US            = int64_t(CONTINUOUS_HOLD_MS) * 1000;
constexpr int64_t POSTFLOW_MARGIN_US = int64_t(POSTFLOW_MARGIN_MS) * 1000;
constexpr int64_t MIN_OPEN_US        = int64_t(TORCH_MIN_OPEN_MS) * 1000;

enum class StartResult : uint8_t { Started, Inhibited, Failed };
enum class SpotResult : uint8_t { Done, Cancelled, Failed };
enum class Gas : uint8_t { Off, On, Unsure };  // the welder's post-flow

volatile State    g_state      = State::Startup;
TaskHandle_t      g_weldTask   = nullptr;
gptimer_handle_t  g_pulseTimer = nullptr;

// Shared by the weld task, the pulse-timer interrupt, the supervisor, the
// display and the web server. Always accessed under g_mux (64-bit values
// are not atomic on this CPU).
portMUX_TYPE      g_mux           = portMUX_INITIALIZER_UNLOCKED;
volatile bool     g_outputOn      = false;
volatile bool     g_fault         = false;
const char*       g_faultShort    = "";     // set once, by the first fault
char              g_faultDetail[96] = "";
volatile bool     g_inhibit       = false;  // settings are being saved
volatile bool     g_continuous    = false;
volatile int64_t  g_pulseStartUs  = 0;
volatile int64_t  g_pulseEndUs    = 0;      // 0 = no pulse yet
volatile int64_t  g_pulseLenUs    = 0;      // length of the pulse running
volatile uint32_t g_weldCount     = 0;
volatile uint32_t g_lastPulseUs   = 0;
volatile int64_t  g_lastWeldAtUs  = 0;
volatile bool     g_lastArcOnly   = false;
volatile int64_t  g_postflowEndUs = 0;      // estimated end of the welder's
                                            // post-flow, 0 = no pulse yet

// ------------------------------------------------------------------ I/O ---

void setTorchSwitch(bool closed) {
  gpio_set_level(static_cast<gpio_num_t>(PIN_TORCH_OUT),
                 (closed == OUTPUT_ACTIVE_HIGH) ? 1 : 0);
}

bool triggerActive() {
  const int level = digitalRead(PIN_TRIGGER_IN);
  return TRIGGER_ACTIVE_LOW ? (level == LOW) : (level == HIGH);
}

// Waits until the trigger has been continuously active (active = true) or
// released (active = false) for stableMs. Returns false if that has not
// happened within timeoutMs (0 = wait forever).
bool waitTriggerStable(bool active, uint32_t stableMs, uint32_t timeoutMs) {
  const int64_t start       = clockNowUs();
  int64_t       stableSince = start;
  for (;;) {
    const int64_t now = clockNowUs();
    if (triggerActive() != active) {
      stableSince = now;
    } else if (now - stableSince >= int64_t(stableMs) * 1000) {
      return true;
    }
    if (timeoutMs != 0 && now - start >= int64_t(timeoutMs) * 1000) {
      return false;
    }
    vTaskDelay(1);
  }
}

// Watches the trigger until deadlineUs. Returns true once it has been
// released for TRIGGER_RELEASE_MS, false if it is held at the deadline.
// A release that began before the deadline still counts: it gets up to
// TRIGGER_RELEASE_MS past the deadline to prove it is not a glitch.
bool releasedBefore(int64_t deadlineUs) {
  int64_t heldAt = clockNowUs();  // last time seen held
  for (;;) {
    const int64_t now = clockNowUs();
    if (triggerActive()) {
      heldAt = now;
      if (now >= deadlineUs) {
        return false;
      }
    } else if (now - heldAt >= RELEASE_US) {
      return true;
    }
    vTaskDelay(1);
  }
}

bool outputIsOn() {
  portENTER_CRITICAL(&g_mux);
  const bool on = g_outputOn;
  portEXIT_CRITICAL(&g_mux);
  return on;
}

int64_t lastPulseEndUs() {
  portENTER_CRITICAL(&g_mux);
  const int64_t end = g_pulseEndUs;
  portEXIT_CRITICAL(&g_mux);
  return end;
}

void setContinuous(bool on) {
  portENTER_CRITICAL(&g_mux);
  g_continuous = on;
  portEXIT_CRITICAL(&g_mux);
}

// Where the welder is in its post-flow at time `now`, as far as this unit
// can tell. Near the estimated end the answer is Unsure.
Gas gasPhase(int64_t now, int64_t postflowEndUs) {
  if (!WELDER_SKIPS_PREFLOW_IN_POSTFLOW || postflowEndUs == 0) {
    return Gas::Off;
  }
  if (now < postflowEndUs - POSTFLOW_MARGIN_US) {
    return Gas::On;
  }
  if (now < postflowEndUs + POSTFLOW_MARGIN_US) {
    return Gas::Unsure;
  }
  return Gas::Off;
}

// ------------------------------------------------------- Output control ---

// Forces the torch switch open and latches a fault until reset.
// shortText goes on the LCD (max 21 characters), detail on the web page
// and the serial log. Only the first fault's text is kept.
void enterFault(const char* shortText, const char* detail) {
  portENTER_CRITICAL(&g_mux);
  setTorchSwitch(false);
  g_outputOn = false;
  const bool first = !g_fault;
  if (first) {
    g_faultShort = shortText;
    strncpy(g_faultDetail, detail, sizeof g_faultDetail - 1);
    g_faultDetail[sizeof g_faultDetail - 1] = '\0';
  }
  g_fault = true;
  portEXIT_CRITICAL(&g_mux);
  gptimer_stop(g_pulseTimer);  // errors if the timer is idle - harmless
  g_state = State::Fault;
  Serial.printf("FAULT: %s. Torch output forced open; reset to clear.\n",
                detail);
}

void timerFault(const char* what, esp_err_t err) {
  char detail[96];
  snprintf(detail, sizeof detail, "%s (%s)", what, esp_err_to_name(err));
  enterFault("TIMER ERROR", detail);
}

// Hardware timer alarm interrupt: this is what ends every weld pulse.
// Being an interrupt, it is not held up by Wi-Fi or any other task.
bool IRAM_ATTR onPulseAlarm(gptimer_handle_t timer,
                            const gptimer_alarm_event_data_t*, void*) {
  portENTER_CRITICAL_ISR(&g_mux);
  setTorchSwitch(false);
  g_pulseEndUs = clockNowUs();
  g_outputOn   = false;
  portEXIT_CRITICAL_ISR(&g_mux);
  gptimer_stop(timer);
  return false;  // no task woken
}

// Closes the torch switch and starts the one-shot timer that opens it.
// Refuses while settings are being written to flash (Inhibited).
StartResult startPulse(int64_t lenUs) {
  gptimer_alarm_config_t alarm = {};
  alarm.alarm_count = static_cast<uint64_t>(lenUs);  // 1 tick = 1 us
  esp_err_t err = gptimer_set_raw_count(g_pulseTimer, 0);
  if (err == ESP_OK) {
    err = gptimer_set_alarm_action(g_pulseTimer, &alarm);
  }
  if (err != ESP_OK) {
    timerFault("could not set up the pulse timer", err);
    return StartResult::Failed;
  }

  // Output on and timer start happen inside one critical section, so no
  // task switch or flash access can come between them and stretch the
  // pulse. (gptimer_start() is safe here: it never blocks.)
  portENTER_CRITICAL(&g_mux);
  if (g_fault || g_inhibit) {
    const StartResult r = g_fault ? StartResult::Failed : StartResult::Inhibited;
    portEXIT_CRITICAL(&g_mux);
    return r;
  }
  setTorchSwitch(true);
  err = gptimer_start(g_pulseTimer);
  if (err != ESP_OK) {
    setTorchSwitch(false);
    portEXIT_CRITICAL(&g_mux);
    timerFault("could not start the pulse timer", err);
    return StartResult::Failed;
  }
  g_pulseStartUs = clockNowUs();
  g_pulseLenUs   = lenUs;
  g_outputOn     = true;
  portEXIT_CRITICAL(&g_mux);
  return StartResult::Started;
}

// Runs from loop(), independent of the pulse timer and the weld task.
void superviseOutput() {
  const int64_t now = clockNowUs();
  portENTER_CRITICAL(&g_mux);
  const bool    on    = g_outputOn;
  const int64_t start = g_pulseStartUs;
  const int64_t len   = g_pulseLenUs;
  portEXIT_CRITICAL(&g_mux);
  if (on && now - start > len + FAULT_MARGIN_US) {
    char detail[96];
    snprintf(detail, sizeof detail,
             "torch output stayed closed %.1f ms, pulse was %.1f ms",
             (now - start) / 1000.0, len / 1000.0);
    enterFault("PULSE TOO LONG", detail);
  }
}

// ---------------------------------------------------------- Weld logic ---

// Fires one pulse with the settings as they are right now and waits for it
// to end: the arc time only while the welder is still in post-flow,
// otherwise pre-flow + arc. Close to the end of post-flow it first waits
// until post-flow has surely ended. With cancelOnRelease (continuous mode)
// a release during that wait cancels the pulse; a confirmed single-mode
// press always gets its spot.
SpotResult fireSpot(bool cancelOnRelease) {
  WeldSettings cfg;
  bool         arcOnly = false;
  for (;;) {
    cfg = settingsGet();
    portENTER_CRITICAL(&g_mux);
    const int64_t lastEnd     = g_pulseEndUs;
    const int64_t postflowEnd = g_postflowEndUs;
    portEXIT_CRITICAL(&g_mux);
    const int64_t now = clockNowUs();

    // Leave the switch open long enough for the welder to see it open.
    if (lastEnd != 0 && now < lastEnd + MIN_OPEN_US) {
      vTaskDelay(1);
      continue;
    }

    const Gas gas = gasPhase(now, postflowEnd);
    if (gas == Gas::Unsure) {
      g_state = State::PostflowWait;
      const int64_t until = postflowEnd + POSTFLOW_MARGIN_US;
      if (cancelOnRelease) {
        if (releasedBefore(until)) {
          return SpotResult::Cancelled;
        }
      }
      while (clockNowUs() < until) {
        vTaskDelay(1);
      }
      continue;  // gas is off now: full pulse
    }

    // The timer interrupt ends the pulse; the supervisor in loop()
    // forces it off if that ever fails.
    arcOnly = (gas == Gas::On);
    const uint32_t lenMs = arcOnly ? cfg.arcMs : pulseWidthMs(cfg);
    g_state = State::Pulsing;
    const StartResult started = startPulse(int64_t(lenMs) * 1000);
    if (started == StartResult::Started) {
      break;
    }
    if (started == StartResult::Failed) {
      return SpotResult::Failed;
    }
    vTaskDelay(1);  // settings are being saved to flash: a few ms
  }

  while (outputIsOn()) {
    vTaskDelay(1);
  }
  if (g_fault) {
    return SpotResult::Failed;
  }

  portENTER_CRITICAL(&g_mux);
  const int64_t startUs = g_pulseStartUs;
  const int64_t widthUs = g_pulseEndUs - startUs;
  g_lastPulseUs         = static_cast<uint32_t>(widthUs);
  g_lastWeldAtUs        = startUs;
  g_lastArcOnly         = arcOnly;
  g_postflowEndUs       = g_pulseEndUs + int64_t(cfg.postflowMs) * 1000;
  const uint32_t count  = g_weldCount + 1;
  g_weldCount           = count;
  const bool continuous = g_continuous;
  portEXIT_CRITICAL(&g_mux);

  char detail[48];
  if (arcOnly) {
    snprintf(detail, sizeof detail, "arc %lu, gas still on",
             static_cast<unsigned long>(cfg.arcMs));
  } else {
    snprintf(detail, sizeof detail, "pre-flow %lu + arc %lu",
             static_cast<unsigned long>(cfg.preflowMs),
             static_cast<unsigned long>(cfg.arcMs));
  }
  Serial.printf("Weld #%lu at %.3f s%s: torch switch closed %.2f ms (%s)\n",
                static_cast<unsigned long>(count),
                (startUs - diagBootUs()) / 1e6,
                continuous ? " [continuous]" : "", widthUs / 1000.0, detail);
  return SpotResult::Done;
}

[[noreturn]] void haltOnFault() {
  g_state = State::Fault;
  for (;;) {
    vTaskSuspend(nullptr);  // only a reset clears a fault
  }
}

void IRAM_ATTR onTriggerEdge() {
  BaseType_t woken = pdFALSE;
  vTaskNotifyGiveFromISR(g_weldTask, &woken);
  if (woken == pdTRUE) {
    portYIELD_FROM_ISR();
  }
}

void weldTask(void*) {
  vTaskDelay(pdMS_TO_TICKS(STARTUP_HOLDOFF_MS));

  // A trigger already held at power-up must be released first, so a held
  // or shorted pedal can never fire a weld by itself.
  g_state = State::WaitRelease;
  waitTriggerStable(false, TRIGGER_RELEASE_MS, 0);

  for (;;) {
    // 1. Single mode, armed: drop edges seen while busy, wait for a fresh one.
    ulTaskNotifyTake(pdTRUE, 0);
    g_state = State::Armed;
    if (!triggerActive()) {  // already active = pressed this very moment
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    }

    // 2. Confirm a real press: the input must settle in the active state.
    g_state = State::Confirming;
    if (TRIGGER_CONFIRM_MS > 0 &&
        !waitTriggerStable(true, TRIGGER_CONFIRM_MS,
                           TRIGGER_CONFIRM_TIMEOUT_MS)) {
      continue;  // noise spike - start over
    }

    // 3. One spot.
    if (fireSpot(false) != SpotResult::Done) {
      haltOnFault();
    }

    // 4. Released within CONTINUOUS_HOLD_MS of the arc's end: stay in
    //    single mode and re-arm.
    g_state = State::Holding;
    int64_t       arcEnd  = lastPulseEndUs();
    const int64_t holdEnd = arcEnd + HOLD_US;
    if (releasedBefore(holdEnd)) {
      continue;
    }

    // 5. Still held: continuous mode until the trigger is released. Each
    //    arc starts one repeat period after the previous one ended (the
    //    first not before the hold is over). The Setup page keeps the
    //    period inside the post-flow, so every repeat is arc only.
    setContinuous(true);
    Serial.println("Continuous mode: trigger still held");
    uint32_t repeats = 0;
    for (;;) {
      g_state = State::Repeating;
      const WeldSettings cfg = settingsGet();
      int64_t next = arcEnd + int64_t(cfg.repeatMs) * 1000;
      if (next < holdEnd) {
        next = holdEnd;
      }
      if (releasedBefore(next)) {
        break;
      }
      const SpotResult r = fireSpot(true);
      if (r == SpotResult::Failed) {
        haltOnFault();
      }
      if (r == SpotResult::Cancelled) {
        break;
      }
      ++repeats;
      arcEnd = lastPulseEndUs();
    }
    setContinuous(false);
    Serial.printf("Single mode: trigger released after %lu repeated arc%s\n",
                  static_cast<unsigned long>(repeats), repeats == 1 ? "" : "s");
  }
}

// ---------------------------------------------------------- Status LED ---

// steady on = armed, off = busy / trigger held,
// slow blink = starting up, fast blink = fault.
void updateStatusLed() {
  if (PIN_STATUS_LED < 0) {
    return;
  }
  const uint32_t ms = millis();
  bool on;
  if (g_fault) {
    on = (ms / 100) % 2;
  } else if (g_state == State::Startup) {
    on = (ms / 500) % 2;
  } else {
    on = (g_state == State::Armed);
  }
  static int lastLevel = -1;
  const int level = on ? HIGH : LOW;
  if (level != lastLevel) {
    digitalWrite(PIN_STATUS_LED, level);
    lastLevel = level;
  }
}

// The bar when the unit is armed in single mode.
BarView armedView(const WelderStatus& s) {
  BarView v;
  if (s.postflowLeftMs > 0) {
    v.kind = BarKind::PostFlow;  // a press now gives an arc-only pulse
    snprintf(v.text, sizeof v.text, "GAS ON %lus",
             static_cast<unsigned long>((s.postflowLeftMs + 999) / 1000));
  } else {
    v.kind = BarKind::Armed;
    strcpy(v.text, "ARMED");
  }
  return v;
}

}  // namespace

void spotWelderBegin() {
  // Torch output first: write the "open" level before enabling the driver,
  // so the pin cannot glitch to "closed" while the board starts.
  setTorchSwitch(false);
  gpio_config_t out = {};
  out.pin_bit_mask  = 1ULL << PIN_TORCH_OUT;
  out.mode          = GPIO_MODE_OUTPUT;
  out.pull_up_en    = GPIO_PULLUP_DISABLE;
  out.pull_down_en  = GPIO_PULLDOWN_DISABLE;
  out.intr_type     = GPIO_INTR_DISABLE;
  gpio_config(&out);
  setTorchSwitch(false);

  if (PIN_STATUS_LED >= 0) {
    pinMode(PIN_STATUS_LED, OUTPUT);
    digitalWrite(PIN_STATUS_LED, LOW);
  }

  uint8_t inputMode = INPUT;
  if (TRIGGER_INTERNAL_PULL) {
    inputMode = TRIGGER_ACTIVE_LOW ? INPUT_PULLUP : INPUT_PULLDOWN;
  }
  pinMode(PIN_TRIGGER_IN, inputMode);

  const WeldSettings cfg = settingsGet();
  char postflowSpot[48] = "";
  if (WELDER_SKIPS_PREFLOW_IN_POSTFLOW) {
    snprintf(postflowSpot, sizeof postflowSpot, ", in post-flow arc only %lu ms",
             static_cast<unsigned long>(cfg.arcMs));
  }
  Serial.printf(
      "\n=== TIG spot-weld timer ===\n"
      "spot %lu ms (pre-flow %lu + arc %lu)%s\n"
      "held %lu ms after a spot -> continuous: arc, %lu ms pause, repeat\n"
      "trigger GPIO%d (%s edge, confirm %lu ms) -> torch output GPIO%d\n",
      static_cast<unsigned long>(pulseWidthMs(cfg)),
      static_cast<unsigned long>(cfg.preflowMs),
      static_cast<unsigned long>(cfg.arcMs), postflowSpot,
      static_cast<unsigned long>(CONTINUOUS_HOLD_MS),
      static_cast<unsigned long>(cfg.repeatMs), PIN_TRIGGER_IN,
      TRIGGER_ACTIVE_LOW ? "falling" : "rising",
      static_cast<unsigned long>(TRIGGER_CONFIRM_MS), PIN_TORCH_OUT);

  // 1 MHz hardware timer; its alarm interrupt ends each pulse.
  gptimer_config_t timerCfg = {};
  timerCfg.clk_src       = GPTIMER_CLK_SRC_DEFAULT;
  timerCfg.direction     = GPTIMER_COUNT_UP;
  timerCfg.resolution_hz = 1000000;
  timerCfg.intr_priority = 3;  // highest level usable from C
  gptimer_event_callbacks_t callbacks = {};
  callbacks.on_alarm = onPulseAlarm;
  esp_err_t err = gptimer_new_timer(&timerCfg, &g_pulseTimer);
  if (err == ESP_OK) {
    err = gptimer_register_event_callbacks(g_pulseTimer, &callbacks, nullptr);
  }
  if (err == ESP_OK) {
    err = gptimer_enable(g_pulseTimer);
  }
  if (err != ESP_OK) {
    timerFault("could not create the pulse timer", err);
    return;
  }

  // Core 1: Wi-Fi, Bluetooth and the TCP/IP stack all run on core 0.
  if (xTaskCreatePinnedToCore(weldTask, "weld", 4096, nullptr, 10,
                              &g_weldTask, 1) != pdPASS) {
    enterFault("TASK ERROR", "could not create the weld task");
    return;
  }
  attachInterrupt(digitalPinToInterrupt(PIN_TRIGGER_IN), onTriggerEdge,
                  TRIGGER_ACTIVE_LOW ? FALLING : RISING);
}

void spotWelderPoll() {
  superviseOutput();
  updateStatusLed();
}

WelderStatus spotWelderStatus() {
  WelderStatus s;
  const int64_t now = clockNowUs();
  portENTER_CRITICAL(&g_mux);
  s.state                   = g_fault ? State::Fault : g_state;
  s.continuous              = g_continuous;
  s.weldCount               = g_weldCount;
  s.lastPulseUs             = g_lastPulseUs;
  s.lastWeldAtUs            = g_lastWeldAtUs;
  s.lastArcOnly             = g_lastArcOnly;
  const int64_t postflowEnd = g_postflowEndUs;
  portEXIT_CRITICAL(&g_mux);

  s.postflowLeftMs = 0;
  if (gasPhase(now, postflowEnd) == Gas::On) {
    s.postflowLeftMs = static_cast<uint32_t>(
        (postflowEnd - POSTFLOW_MARGIN_US - now) / 1000);
  }
  s.triggerActive = triggerActive();
  return s;
}

BarView welderBarView(const WelderStatus& s) {
  BarView v;
  switch (s.state) {
    case State::Startup:
      v.kind = BarKind::Starting;
      strcpy(v.text, "STARTING");
      break;
    case State::WaitRelease:
      // Worth showing only while the pedal is actually still held down.
      if (!s.triggerActive) {
        return armedView(s);
      }
      v.kind = BarKind::Release;
      strcpy(v.text, "RELEASE");
      break;
    case State::Armed:
    case State::Confirming:
      return armedView(s);
    case State::Holding:
      // Still held after a spot: continuous mode follows unless released.
      if (!s.triggerActive) {
        return armedView(s);
      }
      v.kind = BarKind::Release;
      strcpy(v.text, "HOLDING");
      break;
    case State::Pulsing:
      v.kind = BarKind::Welding;
      strcpy(v.text, "WELDING");
      break;
    case State::Repeating:
      v.kind = BarKind::Repeat;
      strcpy(v.text, "REPEAT");
      break;
    case State::PostflowWait:
      v.kind = s.continuous ? BarKind::Repeat : BarKind::Wait;
      strcpy(v.text, s.continuous ? "REPEAT" : "WAIT");
      break;
    case State::Fault:
    default:
      v.kind = BarKind::Fault;
      strcpy(v.text, "FAULT");
      break;
  }
  return v;
}

const char* barKindName(BarKind k) {
  switch (k) {
    case BarKind::Starting: return "starting";
    case BarKind::Armed:    return "armed";
    case BarKind::PostFlow: return "postflow";
    case BarKind::Release:  return "release";
    case BarKind::Welding:  return "welding";
    case BarKind::Repeat:   return "repeat";
    case BarKind::Wait:     return "wait";
    case BarKind::Fault:
    default:                return "fault";
  }
}

const char* spotWelderFaultShort() {
  return g_fault ? g_faultShort : "";
}

const char* spotWelderFaultDetail() {
  return g_fault ? g_faultDetail : "";
}

bool spotWelderHoldOff(uint32_t timeoutMs) {
  portENTER_CRITICAL(&g_mux);
  g_inhibit = true;
  portEXIT_CRITICAL(&g_mux);
  // From here on startPulse() refuses; just wait for a running pulse.
  const int64_t start = clockNowUs();
  while (outputIsOn()) {
    if (clockNowUs() - start >= int64_t(timeoutMs) * 1000) {
      spotWelderResume();
      return false;
    }
    vTaskDelay(1);
  }
  return true;
}

void spotWelderResume() {
  portENTER_CRITICAL(&g_mux);
  g_inhibit = false;
  portEXIT_CRITICAL(&g_mux);
}
