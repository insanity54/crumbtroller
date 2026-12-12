#include "joybus_n64.h"

#include <string.h>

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

JoybusN64Console::JoybusN64Console(PIO pio, uint sm, uint offset, uint pin)
    : _pio(pio),
      _sm(sm),
      _offset(offset),
      _pin(pin),
      _report_raw(reportToRaw(N64_REPORT_NEUTRAL)),
      _rumble(false),
      _last_poll_ms(0),
      _pak_status(PAK_STATUS_NO_PAK) {}

void JoybusN64Console::begin() {
  _config = joybus_program_get_config(_pio, _sm, _offset, _pin);
  joybus_program_receive_init(_pio, _sm, _offset, _pin, &_config);
}

void JoybusN64Console::setReport(const n64_report_t &report) {
  _report_raw = reportToRaw(report);
  __dmb();
}

n64_report_t JoybusN64Console::getReport() const {
  __dmb();
  return rawToReport(_report_raw);
}

bool JoybusN64Console::rumbleActive() const { return _rumble; }
uint32_t JoybusN64Console::lastPollMs() const { return _last_poll_ms; }

void JoybusN64Console::resetReceiver() {
  pio_sm_set_enabled(_pio, _sm, false);
  pio_sm_clear_fifos(_pio, _sm);
  pio_sm_restart(_pio, _sm);
  joybus_program_receive_init(_pio, _sm, _offset, _pin, &_config);
}

int JoybusN64Console::receiveBytes(uint8_t *buf, size_t len, uint timeout_us) {
  size_t count = 0;
  absolute_time_t deadline = make_timeout_time_us(timeout_us);
  while (count < len) {
    if (!pio_sm_is_rx_fifo_empty(_pio, _sm)) {
      uint32_t v = pio_sm_get(_pio, _sm);
      buf[count++] = (uint8_t)(v & 0xFF);
      deadline = make_timeout_time_us(timeout_us); // inter-byte timeout
      continue;
    }
    if (time_reached(deadline)) {
      break;
    }
    tight_loop_contents();
  }
  return (int)count;
}

void JoybusN64Console::sendBytes(const uint8_t *buf, size_t len) {
  pio_sm_set_enabled(_pio, _sm, false);
  pio_sm_init(_pio, _sm, _offset + joybus_offset_write, &_config);
  pio_sm_set_enabled(_pio, _sm, true);

  for (size_t i = 0; i < len; i++) {
    uint32_t w = ((uint32_t)buf[i]) << 24;
    // Mark last byte by setting 9th bit (LSB of shifted-out 9-bit frame) high in our protocol?
    // joybus-pio uses 9-bit OSR: 8 data bits MSB first + 1 stop marker bit; stop marker 1 means stop.
    // Our manual PIO mirrors that: after 8 bits, if osre and x==1 -> stop.
    // So for last byte we should set bit0 (9th shifted bit) to 1.
    if (i == len - 1) {
      w |= 0x00800000u; // put 1 into the 9th bit position expected by out x,1 sequence
    }
    while (pio_sm_is_tx_fifo_full(_pio, _sm)) tight_loop_contents();
    pio_sm_put(_pio, _sm, w);
  }

  // Wait for TX to drain and PIO to return to read mode.
  while (!pio_sm_is_tx_fifo_empty(_pio, _sm)) tight_loop_contents();
  busy_wait_us(80); // allow stop bit + transition
  pio_sm_set_enabled(_pio, _sm, false);
  pio_sm_clear_fifos(_pio, _sm);
  pio_sm_restart(_pio, _sm);
  joybus_program_receive_init(_pio, _sm, _offset, _pin, &_config);
}

uint8_t JoybusN64Console::dataCrc(const uint8_t *data, size_t len) {
  // CRC8 used by N64 accessory data blocks.
  uint8_t crc = 0;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int b = 0; b < 8; b++) {
      if (crc & 0x80) crc = (uint8_t)((crc << 1) ^ 0x85);
      else crc <<= 1;
    }
  }
  return crc;
}

void JoybusN64Console::respondStatus() {
  uint8_t status[3] = {0x05, 0x00, _pak_status};
  sendBytes(status, sizeof(status));
}

void JoybusN64Console::respondReport() {
  n64_report_t r = getReport();
  sendBytes(reinterpret_cast<const uint8_t *>(&r), sizeof(r));
}

void JoybusN64Console::handleAccessoryRead() {
  uint8_t addr[2];
  if (receiveBytes(addr, 2, RX_TIMEOUT_US) != 2) {
    resetReceiver();
    return;
  }
  uint16_t a = ((uint16_t)addr[0] << 8) | (addr[1] & 0xE0);
  uint8_t data[32];
  memset(data, 0x00, sizeof(data));

  if (a == RUMBLE_PAK_ADDR) {
    // Rumble pak id/read behavior: 0x80 filled data is common for rumble pak.
    memset(data, 0x80, sizeof(data));
  } else if (a <= 0x4000) {
    // Controller pak area: report no pak / empty by returning 0x00 and valid CRC.
    memset(data, 0x00, sizeof(data));
  } else {
    memset(data, 0xFF, sizeof(data));
  }

  uint8_t resp[33];
  memcpy(resp, data, 32);
  resp[32] = dataCrc(data, 32);
  busy_wait_us(4);
  sendBytes(resp, sizeof(resp));
}

void JoybusN64Console::handleAccessoryWrite() {
  uint8_t buf[34]; // 2 addr + 32 data
  if (receiveBytes(buf, sizeof(buf), RX_TIMEOUT_US) != (int)sizeof(buf)) {
    resetReceiver();
    return;
  }
  uint16_t a = ((uint16_t)buf[0] << 8) | (buf[1] & 0xE0);
  uint8_t *data = &buf[2];

  // Compute CRC over received data. Real controllers validate addr+data CRC;
  // this is a minimal, useful subset for rumble.
  (void)dataCrc;

  if (a == RUMBLE_PAK_ADDR) {
    _rumble = (data[0] != 0x00);
    _pak_status = PAK_STATUS_RUMBLE;
  }

  uint8_t crc = dataCrc(data, 32);
  busy_wait_us(4);
  sendBytes(&crc, 1);
}

void JoybusN64Console::pollOnce() {
  uint8_t cmd = 0;
  int n = receiveBytes(&cmd, 1, RX_TIMEOUT_US);
  if (n <= 0) return;

  switch (cmd) {
    case 0xFF: // reset
    case 0x00: // info
      busy_wait_us(4);
      respondStatus();
      break;
    case 0x01: { // poll: console sends 2 more bytes (0x03, rumble/motor)
      uint8_t args[2] = {0, 0};
      int m = receiveBytes(args, 2, RX_TIMEOUT_US);
      if (m == 2) {
        _rumble = (args[1] != 0);
        _last_poll_ms = millis();
        busy_wait_us(4);
        respondReport();
      } else {
        resetReceiver();
      }
      break;
    }
    case 0x02:
      handleAccessoryRead();
      break;
    case 0x03:
      handleAccessoryWrite();
      break;
    default:
      // Unknown/unsupported command: wait for bus quiet and reset receiver.
      busy_wait_us(RESET_WAIT_US);
      resetReceiver();
      break;
  }
}
