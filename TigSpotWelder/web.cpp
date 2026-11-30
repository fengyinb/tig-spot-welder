// Web server: status page, setup page and a small JSON API.
//
// Runs in its own low-priority task. Like the display, it only reads status
// snapshots and never drives the torch output. A settings change is applied
// through settingsUpdate(), which keeps flash writes away from weld pulses.
// There is no web endpoint that can start a weld.

#include "web.h"

#include <Arduino.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <stdio.h>
#include <stdlib.h>

#include "config.h"
#include "diag.h"
#include "lan.h"
#include "settings.h"
#include "spot_welder.h"
#include "web_pages.h"

namespace {

WebServer server(80);

void sendJson(int code, const char* body) {
  server.sendHeader("Cache-Control", "no-store");
  server.send(code, "application/json", body);
}

unsigned long toSeconds(int64_t us) {
  return static_cast<unsigned long>(us / 1000000);
}

// Copies text into a JSON string body: the network line can contain a
// Wi-Fi network name, which may hold quotes or backslashes.
void jsonEscape(const char* in, char* out, size_t n) {
  size_t o = 0;
  for (; *in != '\0' && o + 2 < n; ++in) {
    const unsigned char c = static_cast<unsigned char>(*in);
    if (c == '"' || c == '\\') {
      out[o++] = '\\';
      out[o++] = static_cast<char>(c);
    } else if (c >= 0x20) {
      out[o++] = static_cast<char>(c);
    }  // control characters are dropped
  }
  out[o] = '\0';
}

void handleHome() {
  server.send(200, "text/html; charset=utf-8", HOME_HTML);
}

void handleSetupPage() {
  server.send(200, "text/html; charset=utf-8", SETUP_HTML);
}

void handleStatus() {
  const WelderStatus st  = spotWelderStatus();
  const WeldSettings cfg = settingsGet();
  const BarView      bar = welderBarView(st);
  char netText[48];
  char net[96];
  networkDescribe(netText, sizeof netText);
  jsonEscape(netText, net, sizeof net);
  char fault[160];
  jsonEscape(spotWelderFaultDetail(), fault, sizeof fault);
  char crash[300];
  jsonEscape(diagCrashSummary(), crash, sizeof crash);
  const ResetCounts resets   = diagResetCounts();
  const int64_t     glitchAt = diagLastGlitchAtUs();
  const MemoryInfo  mem      = diagMemory();

  char body[1100];
  snprintf(body, sizeof body,
           "{\"state\":\"%s\",\"bar\":\"%s\",\"mode\":\"%s\","
           "\"uptime_s\":%lu,\"pulse_ms\":%lu,\"preflow_ms\":%lu,"
           "\"arc_ms\":%lu,\"postflow_ms\":%lu,\"repeat_ms\":%lu,"
           "\"postflow_left_ms\":%lu,\"weld_count\":%lu,"
           "\"last_pulse_us\":%lu,\"last_weld_s\":%lu,"
           "\"last_arc_only\":%s,\"online\":%s,\"net\":\"%s\","
           "\"fault\":\"%s\",\"last_reset\":\"%s\",\"crash_resets\":%lu,"
           "\"watchdog_resets\":%lu,\"brownout_resets\":%lu,"
           "\"timer_glitches\":%lu,\"last_glitch_ms\":%.1f,"
           "\"last_glitch_s\":%ld,"
           "\"ram_free_kb\":%lu,\"ram_lowest_kb\":%lu,\"psram_kb\":%lu,"
           "\"crash\":\"%s\",\"crash_fresh\":%s}",
           barKindName(bar.kind), bar.text,
           st.continuous ? "continuous" : "single",
           toSeconds(uptimeUs()),
           static_cast<unsigned long>(pulseWidthMs(cfg)),
           static_cast<unsigned long>(cfg.preflowMs),
           static_cast<unsigned long>(cfg.arcMs),
           static_cast<unsigned long>(cfg.postflowMs),
           static_cast<unsigned long>(cfg.repeatMs),
           static_cast<unsigned long>(st.postflowLeftMs),
           static_cast<unsigned long>(st.weldCount),
           static_cast<unsigned long>(st.lastPulseUs),
           toSeconds(st.weldCount > 0 ? st.lastWeldAtUs - diagBootUs() : 0),
           st.lastArcOnly ? "true" : "false",
           networkState() == NetState::Online ? "true" : "false", net, fault,
           diagResetReason(), static_cast<unsigned long>(resets.crashes),
           static_cast<unsigned long>(resets.watchdogs),
           static_cast<unsigned long>(resets.brownouts),
           static_cast<unsigned long>(diagTimerGlitches()),
           diagLastGlitchUs() / 1000.0,
           glitchAt < 0 ? -1L : static_cast<long>(glitchAt / 1000000),
           static_cast<unsigned long>(mem.freeKb),
           static_cast<unsigned long>(mem.lowestKb),
           static_cast<unsigned long>(mem.psramKb),
           crash, diagCrashIsFresh() ? "true" : "false");
  sendJson(200, body);
}

void handleGetSettings() {
  const WeldSettings cfg = settingsGet();
  char body[640];
  snprintf(body, sizeof body,
           "{\"preflow_ms\":%lu,\"postflow_ms\":%lu,\"arc_ms\":%lu,"
           "\"repeat_ms\":%lu,\"repeat_max_ms\":%lu,\"continuous_hold_ms\":%lu,"
           "\"postflow_margin_ms\":%lu,\"skips_preflow_in_postflow\":%s,"
           "\"limits\":{"
           "\"preflow_ms\":[%lu,%lu,%lu],"
           "\"postflow_ms\":[%lu,%lu,%lu],"
           "\"arc_ms\":[%lu,%lu,%lu],"
           "\"repeat_ms\":[%lu,%lu,%lu]}}",
           static_cast<unsigned long>(cfg.preflowMs),
           static_cast<unsigned long>(cfg.postflowMs),
           static_cast<unsigned long>(cfg.arcMs),
           static_cast<unsigned long>(cfg.repeatMs),
           static_cast<unsigned long>(repeatMaxMs(cfg.postflowMs)),
           static_cast<unsigned long>(CONTINUOUS_HOLD_MS),
           static_cast<unsigned long>(POSTFLOW_MARGIN_MS),
           WELDER_SKIPS_PREFLOW_IN_POSTFLOW ? "true" : "false",
           static_cast<unsigned long>(PREFLOW_MIN_MS),
           static_cast<unsigned long>(PREFLOW_MAX_MS),
           static_cast<unsigned long>(PREFLOW_STEP_MS),
           static_cast<unsigned long>(POSTFLOW_MIN_MS),
           static_cast<unsigned long>(POSTFLOW_MAX_MS),
           static_cast<unsigned long>(POSTFLOW_STEP_MS),
           static_cast<unsigned long>(ARC_MIN_MS),
           static_cast<unsigned long>(ARC_MAX_MS),
           static_cast<unsigned long>(ARC_STEP_MS),
           static_cast<unsigned long>(REPEAT_MIN_MS),
           static_cast<unsigned long>(REPEAT_MAX_MS),
           static_cast<unsigned long>(REPEAT_STEP_MS));
  sendJson(200, body);
}

// Reads a whole, non-negative number argument (digits only).
bool argUint(const char* name, uint32_t& out) {
  if (!server.hasArg(name)) {
    return false;
  }
  const String v = server.arg(name);
  if (v.length() == 0 || v.length() > 7) {
    return false;
  }
  for (size_t i = 0; i < v.length(); ++i) {
    if (!isDigit(v[i])) {
      return false;
    }
  }
  out = strtoul(v.c_str(), nullptr, 10);
  return true;
}

// Any subset of the fields may be sent; the others keep their value.
void handlePostSettings() {
  WeldSettings s = settingsGet();
  struct {
    const char* name;
    uint32_t*   value;
  } const fields[] = {{"preflow_ms", &s.preflowMs},
                      {"postflow_ms", &s.postflowMs},
                      {"arc_ms", &s.arcMs},
                      {"repeat_ms", &s.repeatMs}};
  int given = 0;
  for (const auto& f : fields) {
    if (!server.hasArg(f.name)) {
      continue;
    }
    if (!argUint(f.name, *f.value)) {
      char body[128];
      snprintf(body, sizeof body,
               "{\"ok\":false,\"error\":\"%s must be a whole number of "
               "milliseconds\"}",
               f.name);
      sendJson(400, body);
      return;
    }
    ++given;
  }
  if (given == 0) {
    sendJson(400,
             "{\"ok\":false,\"error\":\"send at least one of preflow_ms, "
             "postflow_ms, arc_ms, repeat_ms\"}");
    return;
  }
  if (const char* err = settingsUpdate(s)) {
    char body[224];
    snprintf(body, sizeof body, "{\"ok\":false,\"error\":\"%s\"}", err);
    sendJson(400, body);
    return;
  }
  sendJson(200, "{\"ok\":true}");
}

void handleNotFound() {
  server.send(404, "text/plain", "Not found");
}

void webTask(void*) {
  server.on("/", HTTP_GET, handleHome);
  server.on("/setup", HTTP_GET, handleSetupPage);
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/settings", HTTP_GET, handleGetSettings);
  server.on("/api/settings", HTTP_POST, handlePostSettings);
  server.onNotFound(handleNotFound);
  server.begin();

  bool mdnsStarted = false;
  for (;;) {
    if (!mdnsStarted && networkState() == NetState::Online) {
      if (MDNS.begin(NET_HOSTNAME)) {
        MDNS.addService("http", "tcp", 80);
      }
      mdnsStarted = true;
    }
    server.handleClient();
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

}  // namespace

void webBegin() {
  if (networkState() == NetState::Error || networkState() == NetState::Off) {
    return;  // no network, nothing to serve on
  }
  // Priority 1: far below the weld task (10). Pulses end in an interrupt.
  xTaskCreate(webTask, "web", 8192, nullptr, 1, nullptr);
}
