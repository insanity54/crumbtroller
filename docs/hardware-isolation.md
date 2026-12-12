# Hardware isolation / 5V protection

This project connects an **RP2040 GPIO (3.3V, not 5V-tolerant)** to an **N64 controller data line**. The N64 side is a 3.3V single-wire Joybus bus, but physical protection is still required: wrong connector pinout, a short, hot-plug, ESD, or accidental 5V wiring can kill the RP2040.

> **Software cannot enforce this.** Firmware can only keep the pin open-drain and released when idle. It cannot detect or block 5V. Physical circuit protection is mandatory.

## N64 controller interface (scope)

Controller emulation only. No console power/reset.

| N64 port pin | Signal | Notes |
|---|---|---|
| 1 | 3.3V | Console supply for controller. **Do not connect to RP2040 GPIO.** Do not feed into RP2040 3V3 unless you have a designed power-domain/backfeed strategy. |
| 2 | DATA | Single-wire, half-duplex, open-drain, idle-high, 3.3V logic. |
| 3 | GND | Common ground. |

Verify pinout for your specific connector/cable orientation before wiring.

## Required protection circuit

```text
N64 controller connector                          RP2040-Zero
Pin 1 (3.3V)  --- not connected to RP2040 GPIO ---
Pin 2 (DATA)  ----+---- R1 220R ----+---- GP2 (PIN_N64_DATA)
                  |                 |
                 GND               D1  low-C ESD to 3.3V/GND
                                    |
Pin 3 (GND)   ----------------------+---------------- GND
```

### Bill of materials (protection)

| Ref | Value/Part | Purpose | Notes |
|---|---|---|---|
| R1 | 220Ω, 0805, 1% or 5% | Series current limit / edge damping | 100-330Ω acceptable. Place close to RP2040 pin. Limits fault current if pin is accidentally driven or shorted; keeps 250kHz edges intact. |
| D1 | Low-capacitance ESD protector, 3.3V working | Clamps ESD/transients to safe levels | Must be **low capacitance** (<~1pF preferred, <5pF acceptable) so it doesn't distort 1µs Joybus pulses. Examples: `PESD3V3L1BA,215` (Nexperia, very low C), `TPD1E10B06DPYR` (TI), `ESD5Z3.3T1G` (onsemi, check capacitance). Connect clamp to 3.3V and GND as appropriate for chosen part. |

Optional but good practice:

| Ref | Value/Part | Purpose |
|---|---|---|
| J_N64 | 3-pin connector/header matching your N64 cable | Makes wiring explicit and inspectable |
| TVS | 3.3V TVS for cable ESD | Only if very low capacitance and placed at connector |

## Why this works

- **Series resistor**: if RP2040 is misconfigured as push-pull, or if there is a transient, R1 limits current. 220Ω at 3.3V limits worst-case GPIO fault current to ~15mA; still not ideal, but much better than direct short. It also damps ringing.
- **Low-C ESD diode**: shunts ESD/hot-plug spikes to rails before they reach RP2040. Low capacitance is critical: Joybus has ~1µs low pulses at 250kHz.
- **No 5V level shifter**: N64 data is already 3.3V. A 5V level shifter is unnecessary; a wrong/miswired one can inject 5V.
- **No pull-up to 5V**: N64 console provides pull-up on the controller port. If bench testing without console, pull up to **3.3V only** (1k-4.7k).

## What software enforces

Firmware does the only safe things it can:

- Configures `PIN_N64_DATA` for PIO use and disables RP2040 internal pulls (`gpio_set_pulls(pin,false,false)`).
- PIO transmits by changing **pin direction**, not driving high: logical 1 = input/released, logical 0 = output low.
- Startup leaves line released.
- No `digitalWrite(HIGH)` on N64 data pin.

Firmware **cannot**:

- Detect if 5V is present.
- Protect against wrong wiring.
- Protect against ESD without external hardware.
- Make a 5V-tolerant pin.

## Bench validation before connecting to N64

1. **Do not connect to console yet.**
2. Inspect wiring/pinout against your N64 connector.
3. With board unpowered, check continuity: GP2 -> R1 -> connector DATA, GND common, no short to 5V/3V3.
4. Power RP2040 from USB only. Measure GP2 node: should be high impedance / pulled by console only when connected. On bench without console pull-up, it may float; add temporary 3.3V pull-up for testing.
5. Use logic analyzer at 3.3V thresholds. Confirm signal never exceeds 3.3V.
6. Confirm firmware idles with pin released (input). No active high drive.
7. Only after checks pass, connect to N64 with common ground first, then data.

## Common failure modes

| Mistake | Result | Prevention |
|---|---|---|
| Data wired to N64 3.3V pin | RP2040 pin held high, no comms; possible stress | Verify connector pinout |
| Data wired to 5V / wrong pin | RP2040 GPIO damage likely | Meter before connecting; series R + ESD help but are not guaranteed protection |
| Missing ground | No comms, undefined levels | Common GND required |
| Strong pull-up to 5V | RP2040 overvoltage | Pull up to 3.3V only if needed |
| Firmware drives pin high | Bus contention with console pull-up | Open-drain PIO only; code review |
| Long unshielded wire | Timing errors/ESD susceptibility | Keep short; add ESD at connector |

## Recommended KiCad additions

Add to the schematic/PCB:

- `J_N64` 1x03 connector (3.3V/DATA/GND) or project-specific N64 controller connector footprint.
- `R1` 220Ω 0805 in series on DATA, close to RP2040-Zero.
- `D1` low-cap ESD protector at connector/DATA line.
- Net labels: `N64_DATA`, `N64_GND`. Do not route N64 3.3V into RP2040 GPIO.
- Keep `N64_DATA` trace short, away from noisy switching nodes.
