#pragma once

#include <Arduino.h>

// Waveshare RP2040-Zero pin assignments.
// Validate against your physical board/pinout before wiring.

// N64 controller data line. Must be 3.3V-only through an isolation/protection stage.
// See docs/hardware-isolation.md.
constexpr uint8_t PIN_N64_DATA = 2;

// Optional debug LED (RP2040-Zero has WS2812 on GP16 and no simple LED;
// leave unset by default).
constexpr int PIN_STATUS_LED = -1;

// USB CDC control API
constexpr uint32_t USB_SERIAL_BAUD = 115200; // ignored by USB CDC, kept for clarity
constexpr size_t USB_CMD_MAX_LEN = 128;

// N64 report stale timeout. If no valid PC update arrives within this window,
// the firmware can optionally fall back to neutral. 0 disables timeout.
constexpr uint32_t INPUT_TIMEOUT_MS = 0;

// Identify as standard N64 controller with no accessory pak inserted.
// Status bits: 0x01 pak present, 0x02 pak removed, 0x04 addr CRC error on last pak cmd.
constexpr uint8_t N64_STATUS_NO_PAK = 0x02;
constexpr uint8_t N64_STATUS_RUMBLE_PAK = 0x01;
