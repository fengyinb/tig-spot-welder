// Network: Wi-Fi with Bluetooth LE setup, the on-board W5500 Ethernet, or
// off, chosen by NET_MODE in config.h. The address always comes from DHCP.
//
// Wi-Fi setup (Espressif's provisioning manager, security 1 with a PIN):
//   1. With no network stored, the board advertises over Bluetooth LE as
//      PROV_TIG_xxxxxx. The LCD shows that name and a random 8-digit PIN.
//   2. The "ESP BLE Provisioning" phone app connects with the PIN, lists the
//      Wi-Fi networks the board can see, and sends the chosen network's name
//      and password over an encrypted session.
//   3. If the board can join, the Wi-Fi driver keeps the network in flash
//      and Bluetooth is shut down, freeing its memory. If not (wrong
//      password, network not found), the app says so and you can retry.
//   Holding BOOT for WIFI_RESET_HOLD_MS forgets the network; releasing it
//   restarts the board into setup.
//
// Ethernet: the W5500 runs on SPI3 through the ESP-IDF SPI driver,
// interrupt driven (INT on GPIO14). Its reset pin is shared with the LCD
// (GPIO15), so the driver gets rst = -1 and setup() resets the chip once.
//
// (This module is "lan", not "network": on Windows a network.h in the
// sketch would shadow the core's Network.h, which ETH.h and WiFi.h need.)

#include "lan.h"

#include <Arduino.h>
#include <ETH.h>
#include <WiFi.h>
#include <WiFiProv.h>
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "diag.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "spot_welder.h"

namespace {

volatile NetState g_netState  = NetState::Starting;
volatile uint32_t g_ip        = 0;      // network byte order, as lwIP has it
volatile bool     g_forgotten = false;  // BOOT held: waiting for release

// Bluetooth setup name and PIN: written once before setup starts.
char g_provName[20] = "";
char g_provPin[12]  = "";

// Name of the Wi-Fi network being joined. Written by the event task.
portMUX_TYPE g_ssidMux = portMUX_INITIALIZER_UNLOCKED;
char         g_ssid[33] = "";

void setSsid(const uint8_t* ssid) {  // ssid: 32 bytes, maybe not terminated
  portENTER_CRITICAL(&g_ssidMux);
  memcpy(g_ssid, ssid, sizeof g_ssid - 1);
  g_ssid[sizeof g_ssid - 1] = '\0';
  portEXIT_CRITICAL(&g_ssidMux);
}

void getSsid(char* out, size_t n) {
  portENTER_CRITICAL(&g_ssidMux);
  strncpy(out, g_ssid, n - 1);
  portEXIT_CRITICAL(&g_ssidMux);
  out[n - 1] = '\0';
}

void logOnline(const char* how) {
  const uint32_t ip = g_ip;
  Serial.printf("%s: web page at http://%u.%u.%u.%u/ or http://%s.local/\n",
                how, unsigned(ip & 0xFF), unsigned((ip >> 8) & 0xFF),
                unsigned((ip >> 16) & 0xFF), unsigned(ip >> 24),
                NET_HOSTNAME);
}

void onNetEvent(arduino_event_id_t event, arduino_event_info_t info) {
  static uint8_t lastReason = 0;
  switch (event) {
    // ------------------------------------------------------- Ethernet ---
    case ARDUINO_EVENT_ETH_START:
      ETH.setHostname(NET_HOSTNAME);
      g_netState = NetState::NoCable;
      break;
    case ARDUINO_EVENT_ETH_CONNECTED:
      g_netState = NetState::WaitingDhcp;
      Serial.println("Ethernet: link up, waiting for DHCP");
      break;
    case ARDUINO_EVENT_ETH_GOT_IP:
      g_ip       = info.got_ip.ip_info.ip.addr;
      g_netState = NetState::Online;
      logOnline("Ethernet");
      break;
    case ARDUINO_EVENT_ETH_LOST_IP:
      g_netState = NetState::WaitingDhcp;
      Serial.println("Ethernet: lost IP address");
      break;
    case ARDUINO_EVENT_ETH_DISCONNECTED:
      g_netState = NetState::NoCable;
      Serial.println("Ethernet: cable unplugged");
      break;

    // ------------------------------------------ Wi-Fi setup over BLE ---
    case ARDUINO_EVENT_PROV_START:
      g_netState = NetState::Provisioning;
      Serial.printf(
          "Wi-Fi setup over Bluetooth: in the ESP BLE Provisioning app, "
          "pick %s and enter PIN %s (or scan this QR code)\n",
          g_provName, g_provPin);
      WiFiProv.printQR(g_provName, g_provPin, "ble");
      break;
    case ARDUINO_EVENT_PROV_CRED_RECV: {
      setSsid(info.prov_cred_recv.ssid);
      char ssid[33];
      getSsid(ssid, sizeof ssid);
      g_netState = NetState::Connecting;
      Serial.printf("Wi-Fi setup: trying network \"%s\"\n", ssid);
      break;
    }
    case ARDUINO_EVENT_PROV_CRED_FAIL:
      Serial.printf("Wi-Fi setup: %s. Try again in the app.\n",
                    info.prov_fail_reason == NETWORK_PROV_WIFI_STA_AUTH_ERROR
                        ? "wrong password"
                        : "network not found");
      network_prov_mgr_reset_wifi_sm_state_on_failure();
      g_netState = NetState::Provisioning;
      break;
    case ARDUINO_EVENT_PROV_CRED_SUCCESS:
      Serial.println("Wi-Fi setup: connected, network saved");
      break;
    case ARDUINO_EVENT_PROV_END:
      Serial.println("Wi-Fi setup finished: Bluetooth off");
      break;

    // ---------------------------------------------------------- Wi-Fi ---
    case ARDUINO_EVENT_WIFI_STA_CONNECTED:
      if (g_netState != NetState::Provisioning) {
        g_netState = NetState::WaitingDhcp;
      }
      lastReason = 0;
      break;
    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
      g_ip       = info.got_ip.ip_info.ip.addr;
      g_netState = NetState::Online;
      logOnline("Wi-Fi");
      break;
    case ARDUINO_EVENT_WIFI_STA_LOST_IP:
      if (g_netState == NetState::Online) {
        g_netState = NetState::WaitingDhcp;
      }
      break;
    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED: {
      if (g_netState == NetState::Provisioning) {
        break;  // the app reports setup failures itself
      }
      // Log once per change, not on every automatic retry. ASSOC_LEAVE and
      // STA_LEAVING are the station's own disconnect between retries.
      const uint8_t reason = info.wifi_sta_disconnected.reason;
      if (reason == WIFI_REASON_ASSOC_LEAVE ||
          reason == WIFI_REASON_STA_LEAVING) {
        if (g_netState == NetState::Online) {
          g_netState = NetState::Connecting;
        }
        break;
      }
      if (g_netState == NetState::Online || reason != lastReason) {
        Serial.printf("Wi-Fi: not connected (%s), retrying\n",
                      WiFi.STA.disconnectReasonName(
                          static_cast<wifi_err_reason_t>(reason)));
      }
      lastReason = reason;
      g_netState = NetState::Connecting;
      break;
    }
    default:
      break;
  }
}

void deselectW5500() {
  pinMode(ETH_PIN_CS, OUTPUT);
  digitalWrite(ETH_PIN_CS, HIGH);
}

void ethernetBegin() {
  Network.onEvent(onNetEvent);
  const bool ok = ETH.begin(ETH_PHY_W5500, 1, ETH_PIN_CS, ETH_PIN_INT,
                            -1 /* reset: shared, see config.h */, SPI3_HOST,
                            ETH_PIN_SCLK, ETH_PIN_MISO, ETH_PIN_MOSI);
  if (!ok) {
    g_netState = NetState::Error;
    Serial.println("Ethernet: W5500 not responding - no network");
  }
}

void wifiBegin() {
  deselectW5500();
  if (PIN_WIFI_RESET_BUTTON >= 0) {
    pinMode(PIN_WIFI_RESET_BUTTON, INPUT);  // BOOT has a 10k pull-up (R2)
  }
  Network.onEvent(onNetEvent);
  WiFi.setHostname(NET_HOSTNAME);  // before the interface starts

  uint8_t mac[6] = {};
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  snprintf(g_provName, sizeof g_provName, "PROV_TIG_%02X%02X%02X", mac[3],
           mac[4], mac[5]);
  snprintf(g_provPin, sizeof g_provPin, "%08lu",
           static_cast<unsigned long>(esp_random() % 100000000UL));

  // Starts Wi-Fi and the provisioning manager, and finds out whether a
  // network is already stored.
  WiFiProv.initProvision(NETWORK_PROV_SCHEME_BLE,
                         NETWORK_PROV_SCHEME_HANDLER_FREE_BTDM);
  bool provisioned = false;
  if (network_prov_mgr_is_wifi_provisioned(&provisioned) != ESP_OK) {
    g_netState = NetState::Error;
    Serial.println("Wi-Fi: failed to start - no network");
    return;
  }
  if (provisioned) {
    wifi_config_t conf = {};
    if (esp_wifi_get_config(WIFI_IF_STA, &conf) == ESP_OK) {
      setSsid(conf.sta.ssid);
    }
    char ssid[33];
    getSsid(ssid, sizeof ssid);
    g_netState = NetState::Connecting;
    Serial.printf("Wi-Fi: joining \"%s\" (hold BOOT %lu s to change it)\n",
                  ssid,
                  static_cast<unsigned long>(WIFI_RESET_HOLD_MS / 1000));
  }
  // Not provisioned: starts Bluetooth setup (PROV_START event).
  // Provisioned: joins the stored network and frees the manager.
  WiFiProv.beginProvision(NETWORK_PROV_SCHEME_BLE,
                          NETWORK_PROV_SCHEME_HANDLER_FREE_BTDM,
                          NETWORK_PROV_SECURITY_1, g_provPin, g_provName);
}

// A restart or a flash erase must never cut a weld short.
bool welderIdle() {
  switch (spotWelderStatus().state) {
    case WelderState::Startup:
    case WelderState::WaitRelease:
    case WelderState::Armed:
    case WelderState::Fault:
      return true;
    default:
      return false;
  }
}

}  // namespace

void networkBegin() {
  switch (NET_MODE) {
    case NetMode::WiFi:
      wifiBegin();
      break;
    case NetMode::Ethernet:
      ethernetBegin();
      break;
    case NetMode::Off:
    default:
      deselectW5500();
      g_netState = NetState::Off;
      Serial.println("Network: off (NET_MODE in config.h)");
      break;
  }
}

void networkPoll() {
  if (NET_MODE != NetMode::WiFi || PIN_WIFI_RESET_BUTTON < 0 ||
      g_netState == NetState::Error) {
    return;
  }
  static int64_t pressedAt = 0;  // 0 = not pressed
  const bool     pressed   = digitalRead(PIN_WIFI_RESET_BUTTON) == LOW;
  const int64_t  now       = clockNowUs() / 1000;  // ms, glitch-corrected

  if (g_forgotten) {
    if (!pressed && welderIdle()) {
      Serial.println("Restarting into Wi-Fi setup");
      Serial.flush();
      ESP.restart();
    }
    return;
  }
  if (!pressed) {
    pressedAt = 0;
    return;
  }
  if (pressedAt == 0) {
    pressedAt = now | 1;
    return;
  }
  if (now - pressedAt < int64_t(WIFI_RESET_HOLD_MS) || !welderIdle()) {
    return;
  }
  // Erasing writes to flash: keep weld pulses away from it.
  if (!spotWelderHoldOff(PREFLOW_MAX_MS + ARC_MAX_MS + 500)) {
    return;  // a pulse is still running - try again on the next poll
  }
  const bool erased = WiFi.eraseAP();
  spotWelderResume();
  Serial.printf("BOOT held: Wi-Fi network %s. Release BOOT to restart into "
                "Bluetooth setup.\n",
                erased ? "forgotten" : "NOT forgotten (erase failed)");
  g_forgotten = true;
}

NetState networkState() {
  return g_netState;
}

void networkDescribe(char* out, size_t n) {
  const char* const lan = NET_MODE == NetMode::WiFi ? "WiFi" : "LAN";
  if (g_forgotten) {
    snprintf(out, n, "Release BOOT button");
    return;
  }
  switch (g_netState) {
    case NetState::Online: {
      const uint32_t ip = g_ip;
      snprintf(out, n, "IP %u.%u.%u.%u", unsigned(ip & 0xFF),
               unsigned((ip >> 8) & 0xFF), unsigned((ip >> 16) & 0xFF),
               unsigned(ip >> 24));
      break;
    }
    case NetState::Provisioning:
      // Name and PIN take turns, 3 s each: the line holds 21 characters.
      if ((millis() / 3000) % 2 == 0) {
        snprintf(out, n, "BLE %s", g_provName);
      } else {
        snprintf(out, n, "BLE PIN %s", g_provPin);
      }
      break;
    case NetState::Connecting: {
      char ssid[33];
      getSsid(ssid, sizeof ssid);
      snprintf(out, n, "WiFi: %s", ssid[0] != '\0' ? ssid : "connecting");
      break;
    }
    case NetState::NoCable:
      snprintf(out, n, "LAN: no cable");
      break;
    case NetState::WaitingDhcp:
      snprintf(out, n, "%s: getting address", lan);
      break;
    case NetState::Error:
      snprintf(out, n, "%s",
               NET_MODE == NetMode::WiFi ? "WiFi: failed to start"
                                         : "LAN: W5500 not found");
      break;
    case NetState::Off:
      snprintf(out, n, "Network off");
      break;
    case NetState::Starting:
    default:
      snprintf(out, n, "%s: starting", lan);
      break;
  }
}
