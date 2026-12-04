#!/usr/bin/env bash
set -euo pipefail

PROJECT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
FQBN="STMicroelectronics:stm32:GenF0:pnum=GENERIC_F072CBTX"
CORE_ID="STMicroelectronics:stm32"
CORE_VERSION="3.1.0"
BUILD_DIR="${BUILD_DIR:-$HOME/build-fmdx-tef-headless-fixed}"
OUTPUT_BIN="$HOME/FM-DX-Tuner-TEF668X-Headless.bin"

if ! command -v arduino-cli >/dev/null 2>&1; then
    echo "FEHLER: arduino-cli wurde nicht gefunden." >&2
    exit 1
fi

if ! arduino-cli core list | awk -v id="$CORE_ID" -v ver="$CORE_VERSION" \
    '$1 == id && $2 == ver { found = 1 } END { exit !found }'; then
    echo "FEHLER: STM32-Core $CORE_VERSION fehlt. Installiert sein muss $CORE_ID $CORE_VERSION." >&2
    arduino-cli core list >&2 || true
    exit 1
fi

mkdir -p "$BUILD_DIR"

echo "Projekt:  $PROJECT_DIR"
echo "Board:    $FQBN"
echo "Core:     $CORE_ID $CORE_VERSION"
echo "Build:    $BUILD_DIR"

echo
echo "===== FIRMWARE-KOMPILIERUNG ====="
arduino-cli compile \
    --fqbn "$FQBN" \
    --warnings all \
    --build-path "$BUILD_DIR" \
    "$PROJECT_DIR"

BUILT_BIN="$BUILD_DIR/FM-DX-Tuner-TEF668X-Headless.ino.bin"
if [[ ! -s "$BUILT_BIN" ]]; then
    echo "FEHLER: Build meldete Erfolg, aber $BUILT_BIN fehlt oder ist leer." >&2
    exit 1
fi

install -m 0644 "$BUILT_BIN" "$OUTPUT_BIN"

echo
echo "===== FERTIGE FIRMWARE ====="
ls -lh "$OUTPUT_BIN"
sha256sum "$OUTPUT_BIN"
echo
echo "Firmware erstellt. Es wurde NICHTS auf den Tuner geflasht."
