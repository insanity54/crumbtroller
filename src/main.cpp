#include <Arduino.h>
#include <pico/multicore.h>
#include <hardware/pio.h>

#include "config.h"
#include "joybus_n64.h"

// Shared controller state. Core 0 writes, Core 1 reads on poll response.
static volatile uint32_t g_report_raw;
static volatile uint32_t g_last_update_ms = 0;
static uint32_t g_seq = 0;

static JoybusN64Console *g_console = nullptr;

static inline uint32_t reportToRaw(const n64_report_t &r) {
  uint32_t v;
  memcpy(&v, &r, sizeof(v));
  return v;
}

static inline n64_report_t rawToReport(uint32_t v) {
  n64_report_t r;
  memcpy(&r, &v, sizeof(r));
  return r;
}

static void setReport(const n64_report_t &r) {
  uint32_t raw = reportToRaw(r);
  __dmb();
  g_report_raw = raw;
  g_last_update_ms = millis();
  g_seq++;
  __dmb();
  if (g_console) g_console->setReport(r);
}

static n64_report_t getReport() {
  return rawToReport(g_report_raw);
}

// --- Simple line-based USB CDC API ---
// Commands:
//   PING
//   INFO
//   STATE
//   NEUTRAL
//   SET <btn_hex16> <stick_x> <stick_y>   (stick signed -128..127)
//   PRESS <BUTTON>
//   RELEASE <BUTTON>
// Buttons: A B Z START DU DD DL DR L R CU CD CL CR

struct ButtonMap { const char *name; uint16_t mask; };
static const ButtonMap kButtons[] = {
  {"A", 0x8000}, {"B", 0x4000}, {"Z", 0x2000}, {"START", 0x1000},
  {"DU", 0x0800}, {"DD", 0x0400}, {"DL", 0x0200}, {"DR", 0x0100},
  {"L", 0x0020}, {"R", 0x0010}, {"CU", 0x0008}, {"CD", 0x0004},
  {"CL", 0x0002}, {"CR", 0x0001},
};

static uint16_t reportButtons(const n64_report_t &r) {
  uint16_t b = 0;
  if (r.a) b |= 0x8000;
  if (r.b) b |= 0x4000;
  if (r.z) b |= 0x2000;
  if (r.start) b |= 0x1000;
  if (r.dpad_up) b |= 0x0800;
  if (r.dpad_down) b |= 0x0400;
  if (r.dpad_left) b |= 0x0200;
  if (r.dpad_right) b |= 0x0100;
  if (r.l) b |= 0x0020;
  if (r.r) b |= 0x0010;
  if (r.c_up) b |= 0x0008;
  if (r.c_down) b |= 0x0004;
  if (r.c_left) b |= 0x0002;
  if (r.c_right) b |= 0x0001;
  return b;
}

static void applyButtons(n64_report_t &r, uint16_t b) {
  r.a = (b & 0x8000) != 0;
  r.b = (b & 0x4000) != 0;
  r.z = (b & 0x2000) != 0;
  r.start = (b & 0x1000) != 0;
  r.dpad_up = (b & 0x0800) != 0;
  r.dpad_down = (b & 0x0400) != 0;
  r.dpad_left = (b & 0x0200) != 0;
  r.dpad_right = (b & 0x0100) != 0;
  r.l = (b & 0x0020) != 0;
  r.r = (b & 0x0010) != 0;
  r.c_up = (b & 0x0008) != 0;
  r.c_down = (b & 0x0004) != 0;
  r.c_left = (b & 0x0002) != 0;
  r.c_right = (b & 0x0001) != 0;
}

static bool parseButtonName(const String &name, uint16_t &mask) {
  String up = name;
  up.trim();
  up.toUpperCase();
  for (auto &b : kButtons) {
    if (up == b.name) { mask = b.mask; return true; }
  }
  return false;
}

static void printState() {
  n64_report_t r = getReport();
  uint16_t b = reportButtons(r);
  Serial.printf("STATE seq=%lu btn=0x%04X x=%d y=%d rumble=%d last_poll_ms=%lu age_ms=%lu\r\n",
                (unsigned long)g_seq, b, (int)r.stick_x, (int)r.stick_y,
                g_console ? (int)g_console->rumbleActive() : 0,
                g_console ? (unsigned long)g_console->lastPollMs() : 0UL,
                (unsigned long)(millis() - g_last_update_ms));
}

static void handleCommand(String line) {
  line.trim();
  if (line.length() == 0) return;
  String up = line;
  up.toUpperCase();

  if (up == "PING") {
    Serial.println("PONG");
    return;
  }
  if (up == "INFO") {
    Serial.println("INFO device=crumbtroller fw=0.1.0 board=waveshare_rp2040_zero proto=line-v0");
    return;
  }
  if (up == "STATE" || up == "GET_STATE") {
    printState();
    return;
  }
  if (up == "NEUTRAL") {
    setReport(N64_REPORT_NEUTRAL);
    Serial.println("OK NEUTRAL");
    return;
  }
  if (up.startsWith("SET ")) {
    // SET <btn_hex16> <x> <y>  (x,y signed -128..127)
    char buf[USB_CMD_MAX_LEN];
    line.toCharArray(buf, sizeof(buf));
    strtok(buf, " "); // SET
    char *btnTok = strtok(nullptr, " ");
    char *xTok = strtok(nullptr, " ");
    char *yTok = strtok(nullptr, " ");
    if (!btnTok || !xTok || !yTok) { Serial.println("ERR usage: SET <btn_hex16> <x> <y>"); return; }
    char *end = nullptr;
    unsigned long btn = strtoul(btnTok, &end, 16);
    if (end == btnTok || btn > 0xFFFF) { Serial.println("ERR bad_btn"); return; }
    long x = strtol(xTok, &end, 10);
    if (end == xTok || x < -128 || x > 127) { Serial.println("ERR bad_x"); return; }
    long y = strtol(yTok, &end, 10);
    if (end == yTok || y < -128 || y > 127) { Serial.println("ERR bad_y"); return; }
    n64_report_t r = N64_REPORT_NEUTRAL;
    applyButtons(r, (uint16_t)btn);
    r.stick_x = (int8_t)x;
    r.stick_y = (int8_t)y;
    setReport(r);
    Serial.printf("OK SET btn=0x%04lX x=%ld y=%ld\r\n", btn, x, y);
    return;
  }
  if (up.startsWith("PRESS ") || up.startsWith("RELEASE ")) {
    bool press = up.startsWith("PRESS ");
    String name = line.substring(press ? 6 : 8);
    uint16_t mask;
    if (!parseButtonName(name, mask)) { Serial.println("ERR bad_button"); return; }
    n64_report_t r = getReport();
    uint16_t b = reportButtons(r);
    if (press) b |= mask; else b &= ~mask;
    applyButtons(r, b);
    setReport(r);
    Serial.printf("OK %s 0x%04X\r\n", press ? "PRESS" : "RELEASE", mask);
    return;
  }

  Serial.println("ERR unknown_cmd");
}

static void core1JoybusLoop() {
  PIO pio = pio0;
  uint sm = pio_claim_unused_sm(pio, true);
  uint offset = pio_add_program(pio, &joybus_program);
  g_console = new JoybusN64Console(pio, sm, offset, PIN_N64_DATA);
  g_console->begin();
  g_console->setReport(N64_REPORT_NEUTRAL);

  while (true) {
    g_console->pollOnce();
    tight_loop_contents();
  }
}

void setup() {
  g_report_raw = reportToRaw(N64_REPORT_NEUTRAL);
  g_last_update_ms = millis();

  Serial.begin(USB_SERIAL_BAUD);
  // Don't block forever waiting for USB host; N64 side must keep running.
  uint32_t start = millis();
  while (!Serial && (millis() - start) < 1500) delay(10);

  Serial.println("INFO boot crumbtroller");

  // Launch Joybus responder on core1 for timing isolation.
  multicore_launch_core1(core1JoybusLoop);

  Serial.println("READY");
}

static String g_line;

void loop() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      handleCommand(g_line);
      g_line = "";
      continue;
    }
    if (g_line.length() < USB_CMD_MAX_LEN - 1) g_line += c;
    else { g_line = ""; Serial.println("ERR line_too_long"); }
  }

  // Optional stale-input policy (disabled by default).
  if (INPUT_TIMEOUT_MS > 0) {
    uint32_t age = millis() - g_last_update_ms;
    if (age > INPUT_TIMEOUT_MS) {
      setReport(N64_REPORT_NEUTRAL);
    }
  }
}
