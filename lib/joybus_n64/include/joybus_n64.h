#pragma once

#include <Arduino.h>
#include <hardware/pio.h>
#include "joybus.pio.h"

struct n64_report_t {
  // Byte 0
  uint8_t dpad_right : 1;
  uint8_t dpad_left : 1;
  uint8_t dpad_down : 1;
  uint8_t dpad_up : 1;
  uint8_t start : 1;
  uint8_t z : 1;
  uint8_t b : 1;
  uint8_t a : 1;
  // Byte 1
  uint8_t c_right : 1;
  uint8_t c_left : 1;
  uint8_t c_down : 1;
  uint8_t c_up : 1;
  uint8_t r : 1;
  uint8_t l : 1;
  uint8_t reserved1 : 1;
  uint8_t reserved0 : 1;
  // Bytes 2-3: signed -128..127, represented as uint8_t on wire
  int8_t stick_x;
  int8_t stick_y;
} __attribute__((packed));

static_assert(sizeof(n64_report_t) == 4, "n64_report_t must be 4 bytes");

constexpr n64_report_t N64_REPORT_NEUTRAL = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};

class JoybusN64Console {
 public:
  JoybusN64Console(PIO pio, uint sm, uint offset, uint pin);
  void begin();
  // Handle one command/response transaction if data is available.
  // Intended to run on a dedicated core.
  void pollOnce();

  void setReport(const n64_report_t &report);
  n64_report_t getReport() const;
  bool rumbleActive() const;
  uint32_t lastPollMs() const;

 private:
  static constexpr uint RX_TIMEOUT_US = 150;  // per byte while receiving command
  static constexpr uint RESET_WAIT_US = 400;
  static constexpr uint16_t RUMBLE_PAK_ADDR = 0x8000;
  static constexpr uint8_t PAK_STATUS_NO_PAK = 0x02;
  static constexpr uint8_t PAK_STATUS_RUMBLE = 0x01;

  PIO _pio;
  uint _sm;
  uint _offset;
  uint _pin;
  pio_sm_config _config;

  volatile uint32_t _report_raw;
  volatile bool _rumble;
  volatile uint32_t _last_poll_ms;
  uint8_t _pak_status;

  void sendBytes(const uint8_t *buf, size_t len);
  int receiveBytes(uint8_t *buf, size_t len, uint timeout_us);
  void resetReceiver();
  void respondStatus();
  void respondReport();
  void handleAccessoryRead();
  void handleAccessoryWrite();
  static uint8_t dataCrc(const uint8_t *data, size_t len);
};