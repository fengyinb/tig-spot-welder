#pragma once
#include <stddef.h>
#include <stdint.h>

enum class NetState : uint8_t {
  Off,           // NET_MODE = Off
  Starting,
  Provisioning,  // Wi-Fi: no network stored, waiting for the phone app (BLE)
  Connecting,    // Wi-Fi: joining the stored network
  NoCable,       // Ethernet: no link
  WaitingDhcp,   // connected, waiting for an address
  Online,
  Error,         // Wi-Fi or the W5500 failed to start
};

// Starts the network chosen by NET_MODE in config.h. Call from setup()
// after the shared reset line (PIN_SHARED_RST) has been pulsed.
void networkBegin();

// Call continuously from loop(): watches the BOOT button that forgets the
// stored Wi-Fi network.
void networkPoll();

NetState networkState();

// One status line for the LCD and the web page, e.g. "IP 192.168.1.50",
// "BLE PIN 12345678", "WiFi: MyNetwork", "LAN: no cable".
void networkDescribe(char* out, size_t n);
