// Status display on the on-board 1.77" ST7735S TFT (128 x 160, portrait).
//
//   +----------------------+
//   |        ARMED         |  state bar, colour = state
//   |        UPTIME        |
//   |       01:23:45       |  time since this boot, ticks every second
//   |     PULSE WIDTH      |
//   |        700 ms        |  torch-switch pulse = pre-flow + arc
//   |  pre 400 + arc 300   |
//   |      LAST PULSE      |
//   |      700.02 ms       |  measured width of the last weld
//   |   #12 at 01:22:58    |  (or the FAULT reason, or "reset: CRASH")
//   |  ------------------  |
//   |   IP 192.168.1.50    |  network address (DHCP), or the Wi-Fi
//   +----------------------+  setup name and PIN while that is running
//
// The display runs in its own lowest-priority task and only reads status
// snapshots, so it can never delay or change a weld pulse. Text is drawn
// opaque and only when it changes, so the screen does not flicker.

#include "display.h"

#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>
#include <Arduino.h>
#include <SPI.h>
#include <string.h>

#include "config.h"
#include "diag.h"
#include "lan.h"
#include "settings.h"
#include "spot_welder.h"

namespace {

constexpr int16_t SCREEN_W = 128;
constexpr int16_t CHAR_W   = 6;  // classic GFX font cell at text size 1
constexpr int16_t BAR_H    = 20;
constexpr int16_t RULE_Y   = 138;

constexpr uint16_t C_BG       = ST77XX_BLACK;
constexpr uint16_t C_LABEL    = 0x8410;  // grey
constexpr uint16_t C_VALUE    = ST77XX_WHITE;
constexpr uint16_t C_TIME     = ST77XX_CYAN;
constexpr uint16_t C_DETAIL   = ST77XX_YELLOW;
constexpr uint16_t C_NET      = 0xC618;  // light grey
constexpr uint16_t C_DARKGREY = 0x4208;
constexpr uint16_t C_TEAL     = 0x0655;  // #00C8A8: armed, gas still on
constexpr uint16_t C_BLUE     = 0x2B1F;  // #2962FF: continuous mode

// Reset pin -1: GPIO15 also resets the W5500, so setup() resets the LCD
// once (PIN_SHARED_RST) and the driver uses a software reset instead.
Adafruit_ST7735 tft(&SPI, LCD_PIN_CS, LCD_PIN_DC, -1);

// One line of text, centred and padded to a fixed width, redrawn only when
// its text or colours change.
struct Field {
  Field(int16_t y_, uint8_t size_, uint8_t width_)
      : y(y_), size(size_), width(width_) {}
  int16_t  y;
  uint8_t  size;   // GFX text size: 1 = 6x8 px, 2 = 12x16 px
  uint8_t  width;  // characters (size 1: max 21, size 2: max 10)
  char     last[24] = {};
  uint16_t lastFg   = 0;
  uint16_t lastBg   = 0;
};

Field fBar{2, 2, 10};
Field fUptimeLbl{23, 1, 21};
Field fUptime{32, 2, 10};
Field fPulseLbl{53, 1, 21};
Field fPulse{62, 2, 10};
Field fPulseInfo{81, 1, 21};
Field fLastLbl{95, 1, 21};
Field fLast{104, 2, 10};
Field fLastInfo{123, 1, 21};
Field fNet{145, 1, 21};

Field* const ALL_FIELDS[] = {&fBar,     &fUptimeLbl, &fUptime,   &fPulseLbl,
                             &fPulse,   &fPulseInfo, &fLastLbl,  &fLast,
                             &fLastInfo, &fNet};

bool     g_barFilled = false;
uint16_t g_barColour = 0;

void drawField(Field& f, const char* text, uint16_t fg, uint16_t bg) {
  char buf[sizeof f.last];
  const size_t width = f.width < sizeof buf ? f.width : sizeof buf - 1;
  const size_t len   = strnlen(text, width);
  const size_t left  = (width - len) / 2;
  memset(buf, ' ', width);
  memcpy(buf + left, text, len);
  buf[width] = '\0';

  if (fg == f.lastFg && bg == f.lastBg && strcmp(buf, f.last) == 0) {
    return;
  }
  tft.setTextSize(f.size);
  tft.setTextColor(fg, bg);
  tft.setCursor((SCREEN_W - int16_t(width) * CHAR_W * f.size) / 2, f.y);
  tft.print(buf);
  memcpy(f.last, buf, width + 1);
  f.lastFg = fg;
  f.lastBg = bg;
}

void formatHms(char* out, size_t n, int64_t us) {
  const unsigned long s = static_cast<unsigned long>(us / 1000000);
  snprintf(out, n, "%02lu:%02lu:%02lu", s / 3600, (s / 60) % 60, s % 60);
}

void barColours(BarKind kind, uint16_t& fg, uint16_t& bg) {
  switch (kind) {
    case BarKind::Starting: fg = ST77XX_WHITE; bg = C_DARKGREY;    break;
    case BarKind::Armed:    fg = ST77XX_BLACK; bg = ST77XX_GREEN;  break;
    case BarKind::PostFlow: fg = ST77XX_BLACK; bg = C_TEAL;        break;
    case BarKind::Release:  fg = ST77XX_BLACK; bg = ST77XX_YELLOW; break;
    case BarKind::Welding:  fg = ST77XX_WHITE; bg = ST77XX_RED;    break;
    case BarKind::Repeat:   fg = ST77XX_WHITE; bg = C_BLUE;        break;
    case BarKind::Wait:     fg = ST77XX_BLACK; bg = ST77XX_ORANGE; break;
    case BarKind::Fault:
    default:                fg = ST77XX_WHITE; bg = ST77XX_RED;    break;
  }
}

void drawBar(const WelderStatus& st) {
  const BarView bar = welderBarView(st);
  uint16_t fg;
  uint16_t bg;
  barColours(bar.kind, fg, bg);
  if (!g_barFilled || bg != g_barColour) {
    tft.fillRect(0, 0, SCREEN_W, BAR_H, bg);
    g_barFilled = true;
    g_barColour = bg;
    fBar.last[0] = '\0';  // text must be redrawn on the new colour
  }
  drawField(fBar, bar.text, fg, bg);
}

void drawScreen(const WelderStatus& st, const WeldSettings& cfg) {
  char buf[32];
  char hms[16];

  drawBar(st);

  drawField(fUptimeLbl, "UPTIME", C_LABEL, C_BG);
  formatHms(buf, sizeof buf, uptimeUs());
  drawField(fUptime, buf, C_TIME, C_BG);

  drawField(fPulseLbl, "PULSE WIDTH", C_LABEL, C_BG);
  snprintf(buf, sizeof buf, "%lu ms",
           static_cast<unsigned long>(pulseWidthMs(cfg)));
  drawField(fPulse, buf, C_VALUE, C_BG);
  snprintf(buf, sizeof buf, "pre %lu + arc %lu",
           static_cast<unsigned long>(cfg.preflowMs),
           static_cast<unsigned long>(cfg.arcMs));
  drawField(fPulseInfo, buf, C_DETAIL, C_BG);

  drawField(fLastLbl, "LAST PULSE", C_LABEL, C_BG);
  if (st.weldCount == 0) {
    drawField(fLast, "---", C_VALUE, C_BG);
  } else {
    snprintf(buf, sizeof buf, "%.2f ms", st.lastPulseUs / 1000.0);
    drawField(fLast, buf, C_VALUE, C_BG);
  }
  // Info line: why it faulted, else the last weld, else why it last reset.
  if (st.state == WelderState::Fault) {
    drawField(fLastInfo, spotWelderFaultShort(), ST77XX_RED, C_BG);
  } else if (st.weldCount > 0) {
    formatHms(hms, sizeof hms, st.lastWeldAtUs - diagBootUs());
    snprintf(buf, sizeof buf, "#%lu at %s",
             static_cast<unsigned long>(st.weldCount), hms);
    drawField(fLastInfo, buf, C_DETAIL, C_BG);
  } else if (diagResetWasCrash()) {
    snprintf(buf, sizeof buf, "reset: %s", diagResetReason());
    drawField(fLastInfo, buf, ST77XX_RED, C_BG);
  } else {
    drawField(fLastInfo, "no weld yet", C_DETAIL, C_BG);
  }

  networkDescribe(buf, sizeof buf);
  drawField(fNet, buf, C_NET, C_BG);
}

void drawRule() {
  tft.drawFastHLine(8, RULE_Y, SCREEN_W - 16, C_DARKGREY);
}

void initPanel() {
  switch (LCD_PANEL) {
    case LcdPanel::GreenTab: tft.initR(INITR_GREENTAB); break;
    case LcdPanel::RedTab:   tft.initR(INITR_REDTAB);   break;
    default:                 tft.initR(INITR_BLACKTAB); break;
  }
  tft.setSPISpeed(LCD_SPI_HZ);
  tft.setRotation(LCD_ROTATION);
  tft.invertDisplay(LCD_INVERT);
  tft.setTextWrap(false);
  tft.fillScreen(C_BG);
  drawRule();
}

// Repairs a controller scrambled by EMI without blanking the screen:
// re-sends the mode registers and repaints every text field.
void refreshPanel() {
  const uint8_t colmod = 0x05;  // 16-bit colour
  tft.sendCommand(ST77XX_COLMOD, &colmod, 1);
  tft.setRotation(LCD_ROTATION);  // re-sends MADCTL
  tft.invertDisplay(LCD_INVERT);
  tft.sendCommand(ST77XX_NORON);
  tft.sendCommand(ST77XX_DISPON);
  drawRule();
  for (Field* f : ALL_FIELDS) {
    f->last[0] = '\0';
  }
}

void displayTask(void*) {
  SPI.begin(LCD_PIN_SCLK, -1, LCD_PIN_MOSI, -1);  // the LCD is write-only
  initPanel();

  uint32_t lastRefresh = millis();
  for (;;) {
    if (millis() - lastRefresh >= LCD_REFRESH_MS) {
      refreshPanel();
      lastRefresh = millis();
    }
    drawScreen(spotWelderStatus(), settingsGet());
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

}  // namespace

void displayBegin() {
  // Priority 1 = same as loop(), far below the weld task (10) and the
  // timer interrupt that ends the pulse.
  xTaskCreate(displayTask, "display", 4096, nullptr, 1, nullptr);
}
