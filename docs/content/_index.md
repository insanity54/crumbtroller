---
title: "crumbtroller"
---
# crumbtroller

Software-controlled Nintendo 64 controller emulator using a **Waveshare RP2040-Zero** (RP2040, dual-core Cortex-M0+, 2MB flash).

The board connects to an N64 console's controller port data line and emulates a standard controller. A PC connects over USB-C and sends controller state through a simple serial API. Intended uses: AI control, automation, remote control, and test harnesses.

> **Status:** firmware scaffold. Joybus/PIO, USB CDC API, and minimal rumble-pak accessory handling are implemented as a starting point but require hardware validation with a logic analyzer and real N64 before trusting.

## Scope

- ✅ N64 controller emulation over Joybus (PIO)
- ✅ USB CDC PC control API
- ✅ 3.3V isolation/protection guidance
- ✅ Minimal rumble pak accessory handling (`0x02/0x03`, addr `0x8000`, rumble state reported in `STATE`)
- 🚧 Full Controller Pak/mempak emulation (not implemented)
- ❌ Console power/reset control (removed from scope intentionally)

## Hardware

| Item | Notes |
|------|------|
| Waveshare RP2040-Zero | RP2040, 2MB flash, USB-C |
| N64 controller port/cable | Data + GND only; 3.3V logic |
| Protection parts | Series resistor + low-C ESD clamp; see [docs/hardware-isolation.md](docs/hardware-isolation.md) |

![crumbtroller N64 controller wiring diagram](circuit.png)

*N64 extension cable wiring and RP2040-Zero protection circuit.*

### Pin plan

| Function | GPIO | Notes |
|----------|------|-------|
| N64 data | `GP2` | 3.3V open-drain through protection circuit. **Never 5V. Never drive high.** |
| USB | USB-C | PC control API via USB CDC serial |

## Safety / isolation (read before wiring)

**RP2040 GPIO is not 5V tolerant.** N64 controller data is a 3.3V single-wire, bidirectional, open-drain bus. Use protection/isolation as described in [docs/hardware-isolation.md](docs/hardware-isolation.md).

Minimum conservative interface:

- 100R-330R series resistor near RP2040 pin
- Low-capacitance ESD clamp to 3.3V/GND
- Common ground between N64 and RP2040 board
- No 5V on any RP2040 GPIO
- Firmware must release line when idle / transmit logical 1 by input mode (never drive high)

## Firmware layout

```text
.
├── docs/
│   └── hardware-isolation.md   # 5V/3.3V protection guidance
├── include/
│   └── config.h                # Pin/config constants
├── lib/
│   └── joybus_n64/             # Minimal RP2040 PIO Joybus N64 console emulator
│       ├── include/joybus.pio.h
│       ├── include/joybus_n64.h
│       └── src/joybus_n64.cpp
├── src/
│   └── main.cpp                # USB CDC command API + core1 Joybus loop
├── tools/
│   └── n64ctl.py               # Minimal PC CLI client (pyserial)
├── client/                     # Optional desktop app (Dear ImGui + SDL2 + libcurl)
└── platformio.ini              # Earle Philhower Arduino-Pico config
```

## Build

Prerequisites: PlatformIO Core or VS Code + PlatformIO IDE.

```bash
pio run
```

Upload (RP2040-Zero UF2 bootloader: hold BOOT while plugging in, or use picotool upload):

```bash
pio run -t upload
```

Serial monitor:

```bash
pio device monitor -b 115200
```

## USB CDC API (v0 line protocol)

The device accepts newline-terminated commands over USB CDC. Responses are line-based.

| Command | Description | Response |
|---------|-------------|----------|
| `PING` | Liveness check | `PONG` |
| `INFO` | Device/firmware info | `INFO ...` |
| `STATE` | Current controller state | `STATE seq=... btn=0x.... x=.. y=.. rumble=.. last_poll_ms=.. age_ms=..` |
| `NEUTRAL` | Release all buttons, center stick | `OK NEUTRAL` |
| `SET <btn_hex16> <x> <y>` | Set full state. `x`,`y` signed -128..127 | `OK SET ...` |
| `PRESS <BUTTON>` | Press a button | `OK PRESS ...` |
| `RELEASE <BUTTON>` | Release a button | `OK RELEASE ...` |

Buttons: `A B Z START DU DD DL DR L R CU CD CL CR`.

Button bitmask for `SET`: `A=8000 B=4000 Z=2000 START=1000 DU=0800 DD=0400 DL=0200 DR=0100 L=0020 R=0010 CU=0008 CD=0004 CL=0002 CR=0001`.

Example:

```bash
python -m pip install pyserial
./tools/n64ctl.py /dev/ttyACM0 ping
./tools/n64ctl.py /dev/ttyACM0 set 8000 0 0    # A pressed
./tools/n64ctl.py /dev/ttyACM0 set 0000 60 -20 # stick only
./tools/n64ctl.py /dev/ttyACM0 neutral
```

## Desktop client

[`client/`](client/README.md) contains a compact cross-platform app (C++20 + Dear ImGui + SDL2 + libcurl) for driving the controller and mapping YouTube live chat to controller actions. It shows the controller artwork with momentary (hold-only) buttons and a draggable stick that springs back; the SVG and click regions always stay aligned under window scaling. It speaks the USB CDC API above, includes CRUD chat-to-controller mappings with defaults for every button and stick direction, and supports SDL2 gamepads (left stick = analog, A/B/X/Y = A/B/C-left/C-up, D-pad = D-pad, LB/RB = L/R, LT/RT/Back = Z, Start/Back = Start/Z, right stick = C buttons).

```bash
cmake -S client -B client/build -DCMAKE_BUILD_TYPE=Release
cmake --build client/build -j
./client/build/crumbtroller
```

See [client/README.md](client/README.md) for platform dependencies, Google OAuth setup,
mapping semantics, and the config file location.

## Design notes

- **Core split**: Core 1 runs the tight Joybus PIO responder; Core 0 handles USB CDC parsing and updates shared controller state. This avoids USB jitter affecting Joybus turnaround.
- **Latest-state semantics**: PC writes the desired controller state; N64 polls read the latest state.
- **Open-drain only**: the PIO uses pindirs to release the line for logical 1. It must never actively drive 3.3V high.
- **No power/reset control**: intentionally removed; unsafe without proper hardware design.

## Validation checklist

- [ ] Build succeeds in PlatformIO with Earle Philhower core.
- [ ] Logic analyzer shows valid Joybus encoding and 3.3V levels.
- [ ] `INFO/RESET` responds with `05 00 02`.
- [ ] `POLL` returns 4-byte report matching USB-set state.
- [ ] No 5V observed on data line.
- [ ] Real N64 recognizes controller and responds to inputs.

## Future idea

- [ ] Virtual Controller Pak: simulate Controller Pak over USB/API, backed by host files.
