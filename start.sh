#!/usr/bin/env bash
# start.sh ;  Development helper for crumbtroller
#
# Builds and flashes the RP2040-Zero firmware, sanity-checks the USB CDC
# API, opens the serial monitor, and can (re)build/run the desktop client.
#
# Usage:
#   ./start.sh                Build + upload + test + monitor (default)
#   ./start.sh build          Build firmware only (pio run)
#   ./start.sh upload         Build + upload to board (BOOTSEL mode)
#   ./start.sh test [PORT]    Ping / INFO / STATE smoke test
#   ./start.sh monitor [PORT] Open serial monitor (115200 baud)
#   ./start.sh client         Build + run the desktop client (ImGui/SDL2)
#   ./start.sh all            Full flow: fw upload + client build/run
#   ./start.sh help           Show this help
#
# Environment:
#   PORT=/dev/ttyACM1 ./start.sh test
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

BAUD=115200
PORT="${PORT:-}"

# ---------- helpers ----------------------------------------------------------

say()  { printf '\n\033[1;36m==>\033[0m %s\n' "$*"; }
ok()   { printf '\033[1;32m  ✓\033[0m %s\n' "$*"; }
warn() { printf '\033[1;33m  !\033[0m %s\n' "$*" >&2; }
die()  { printf '\033[1;31m✗\033[0m %s\n' "$*" >&2; exit 1; }

pio_cmd() {
  if command -v pio >/dev/null 2>&1; then
    echo pio
  elif command -v platformio >/dev/null 2>&1; then
    echo platformio
  else
    return 1
  fi
}

ensure_pio() {
  command -v pio >/dev/null 2>&1 || command -v platformio >/dev/null 2>&1 || {
    die "PlatformIO not found. Install it with:
  python3 -m pip install --user platformio
or via your distro package manager, then re-run."
  }
}

detect_port() {
  # Explicit PORT wins.
  if [[ -n "${PORT:-}" ]]; then
    echo "$PORT"
    return 0
  fi

  # Try PlatformIO's own device list (it knows about BOOTSEL drives too).
  local pio; pio="$(pio_cmd 2>/dev/null || true)"
  if [[ -n "$pio" ]]; then
    local first
    first="$("$pio" device list 2>/dev/null | awk 'NR==1{print; exit}' || true)"
    if [[ -n "$first" && -e "$first" ]]; then
      echo "$first"
      return 0
    fi
  fi

  # Fallbacks: typical RP2040 CDC device names.
  local c
  for c in /dev/ttyACM* /dev/ttyUSB* /dev/cu.usbmodem* /dev/cu.usbserial*; do
    # shellcheck disable=SC2086
    set -- $c
    if [[ -e "$1" ]]; then
      echo "$1"
      return 0
    fi
  done

  return 1
}

ensure_pyserial() {
  python3 -c 'import serial' >/dev/null 2>&1 || {
    warn "pyserial not installed ;  the smoke test will be skipped."
    warn "Install it with:  python3 -m pip install --user pyserial"
    return 1
  }
}

# ---------- steps ------------------------------------------------------------

build_firmware() {
  local pio; pio="$(pio_cmd)"; ensure_pio
  say "Building firmware ($pio run)"
  "$pio" run
  ok "Firmware built: .pio/build/rp2040-zero/firmware.uf2"
}

upload_firmware() {
  local pio; pio="$(pio_cmd)"; ensure_pio
  say "Uploading firmware ($pio run -t upload)"
  warn "Put the board in BOOTSEL mode if prompted: hold BOOT while plugging in USB"
  "$pio" run -t upload && ok "Upload complete" || {
    warn "Upload failed. Make sure the RP2040-Zero is in BOOTSEL mode (hold BOOT + plug USB, or double-tap reset), then retry."
    return 1
  }
}

test_device() {
  local port="${1:-$(detect_port 2>/dev/null || true)}"
  [[ -n "$port" ]] || die "No serial port found. Plug in the board or set PORT=/dev/ttyACM0"
  ensure_pyserial || return 0

  say "Smoke test on $port"
  ok "PING   -> $(python3 tools/n64ctl.py "$port" ping || echo '(no reply)')"
  ok "INFO   -> $(python3 tools/n64ctl.py "$port" info || echo '(no reply)')"
  ok "STATE  -> $(python3 tools/n64ctl.py "$port" state || echo '(no reply)')"
  python3 tools/n64ctl.py "$port" press A >/dev/null 2>&1 || true
  sleep 0.2
  python3 tools/n64ctl.py "$port" neutral >/dev/null 2>&1 || true
  ok "Pressed A briefly, then NEUTRAL ;  check STATE above for btn=0x8000"
}

monitor_device() {
  local port="${1:-$(detect_port 2>/dev/null || true)}"
  local pio; pio="$(pio_cmd)"; ensure_pio
  [[ -n "$port" ]] || die "No serial port found for monitor."
  say "Serial monitor on $port @ ${BAUD} baud (Ctrl+C to exit)"
  "$pio" device monitor -p "$port" -b "$BAUD"
}

build_client() {
  say "Building desktop client (CMake)"
  command -v cmake >/dev/null 2>&1 || die "cmake not found. Install build tools:
  Debian/Ubuntu: sudo apt-get install build-essential cmake libsdl2-dev libopengl-dev libcurl4-openssl-dev
  macOS:         brew install cmake sdl2 opengl curl"
  cmake -S client -B client/build -DCMAKE_BUILD_TYPE=Release
  cmake --build client/build -j
  ok "Client built: client/build/crumbtroller"
}

run_client() { ./client/build/crumbtroller; }

show_help() {
  sed -n '2,18p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
}

# ---------- main -------------------------------------------------------------

cmd="${1:-default}"
case "$cmd" in
  help|-h|--help)
    show_help
    ;;
  build)
    build_firmware
    ;;
  upload)
    build_firmware
    upload_firmware
    ;;
  test)
    test_device "${2:-}"
    ;;
  monitor)
    monitor_device "${2:-}"
    ;;
  client)
    build_client
    say "Launching desktop client"
    run_client
    ;;
  all)
    build_firmware
    upload_firmware
    test_device
    build_client
    say "Launching desktop client"
    run_client
    ;;
  default)
    build_firmware
    upload_firmware
    port="$(detect_port 2>/dev/null || true)"
    if [[ -n "$port" ]]; then
      test_device "$port"
      monitor_device "$port"
    else
      warn "No CDC port detected after upload ;  skipping test/monitor."
      warn "Re-plug the board (normal USB mode, not BOOTSEL) and try:  ./start.sh test"
    fi
    ;;
  *)
    die "Unknown command '$cmd'. Run './start.sh help'."
    ;;
esac
