#!/bin/bash
# Compiles both ESP32 firmwares (console + hand unit) in every variant used for the
# POC, with the arduino-cli that comes inside Arduino IDE 2 (or one on the PATH).
# Uses the boards and libraries already installed in Arduino IDE. Uploads nothing.
#   tools/compile_firmware.sh            all variants
#   tools/compile_firmware.sh console    only the names that contain "console"
# Log: build/compile_log.txt. Exit code 0 only if every variant compiled.
cd "$(dirname "$0")/.." || exit 1
ROOT="$PWD"
CLI="$(command -v arduino-cli)"
[ -z "$CLI" ] && CLI="/Applications/Arduino IDE.app/Contents/Resources/app/lib/backend/resources/arduino-cli"
[ -x "$CLI" ] || { echo "arduino-cli not found (install Arduino IDE 2 or arduino-cli)"; exit 2; }
BOARD="${BOARD:-esp32:esp32:esp32}"          # ESP32 Dev Module (both boards)
CONSOLE_FQBN="$BOARD:PartitionScheme=min_spiffs"   # console: Minimal SPIFFS (1.9 MB app), as in setup.md
mkdir -p build
LOG="$ROOT/build/compile_log.txt"
: > "$LOG"
python3 tools/build_website.py --check >> "$LOG" 2>&1 || { echo "build_website.py --check failed: see $LOG"; tail -20 "$LOG"; exit 3; }
"$CLI" version >> "$LOG" 2>&1
"$CLI" core list >> "$LOG" 2>&1

# name | sketch folder | board (FQBN) | extra compiler flags
VARIANTS=(
  "console-cloud|ESP32/EscapeBoxConsole|$CONSOLE_FQBN|"
  "console-cloud-debug|ESP32/EscapeBoxConsole|$CONSOLE_FQBN|-DDEBUG_MODE=1"
  "console-gateway|ESP32/EscapeBoxConsole|$CONSOLE_FQBN|-DESCAPE_GATEWAY=1"
  "hand-unit|HandUnit/HandUnit|$BOARD|"
  "hand-unit-debug|HandUnit/HandUnit|$BOARD|-DDEBUG_MODE=1"
  "hand-receiver-test|ESP32/HandReceiverTest|$BOARD|"
)
fail=0; summary=""
for v in "${VARIANTS[@]}"; do
  IFS='|' read -r name sketch fqbn flags <<< "$v"
  [ -n "$1" ] && [[ "$name" != *"$1"* ]] && continue
  echo "== $name ($sketch) $flags" | tee -a "$LOG"
  args=(compile --fqbn "$fqbn" --build-path "/tmp/escapebox-build/$name" --warnings default)
  [ -n "$flags" ] && args+=(--build-property "compiler.cpp.extra_flags=$flags" --build-property "compiler.c.extra_flags=$flags")
  start=$(date +%s)
  if "$CLI" "${args[@]}" "$sketch" >> "$LOG" 2>&1; then
    size=$(grep -E "Sketch uses" "$LOG" | tail -1)
    line="PASS $name ($(( $(date +%s) - start )) s) $size"
  else
    line="FAIL $name (see $LOG)"; fail=1
  fi
  echo "$line" | tee -a "$LOG"; summary="$summary$line"$'\n'
done
echo "== summary" | tee -a "$LOG"; printf "%s" "$summary" | tee -a "$LOG"
exit $fail
