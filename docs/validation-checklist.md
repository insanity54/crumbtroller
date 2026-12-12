# Validation checklist - N64 controller emulation

## Before connecting hardware

- [ ] **Power/voltage check**: N64 controller DATA is 3.3V logic. Meter the target N64 controller port. Do not connect if any intended RP2040 GPIO line is 5V.
- [ ] **Protection parts installed**: 220Ω series resistor on DATA close to RP2040; low-capacitance ESD protector to 3.3V/GND.
- [ ] **Common ground**: N64 GND connected to RP2040-Zero GND.
- [ ] **No 3.3V backfeed**: Do not connect N64 3.3V to RP2040 3V3 unless power domains are intentionally designed.
- [ ] **Pinout verified**: N64 connector/cable pinout confirmed for your physical connector orientation.

## Firmware / signal checks (logic analyzer)

- [ ] GP2 idles high (released, pulled up by N64/bench pull-up).
- [ ] GP2 is never actively driven high by RP2040 (open-drain only).
- [ ] Joybus bit timing looks sane: ~1µs low + 3µs high for 1, ~3µs low + 1µs high for 0, 250kHz nominal.
- [ ] `0xFF`/`0x00` receives and RP2040 responds with `05 00 02`.
- [ ] `0x01` poll receives 3-byte command and RP2040 responds with 4-byte report.
- [ ] Response turnaround is within N64 tolerance (target ~3-4µs after stop bit; verify on real hardware).

## USB API checks

- [ ] `PING` -> `PONG`
- [ ] `INFO` returns device/firmware string.
- [ ] `SET 8000 0 0` sets A button; `STATE` reflects it.
- [ ] `NEUTRAL` clears state.
- [ ] Press/release commands work.
- [ ] Input updates are visible on next N64 poll.

## Real N64 checks

- [ ] N64 detects controller on boot/menu.
- [ ] Button presses register in a known game/controller test.
- [ ] Analog stick values behave correctly (signed X/Y mapping).
- [ ] No resets/glitches during rapid input changes.
- [ ] Rumble: `0x01` poll rumble byte toggles reported rumble state; accessory read/write at `0x8000` behaves plausibly. Full Controller Pak not supported.
