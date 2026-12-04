#!/usr/bin/env bash
# make-card.sh — build the CM5 first-light images and assemble the boot files.
#
# Output: zephyr/cm5-firstlight/card/  (gitignored). Copy its CONTENTS to the
# root of a FAT32 (MBR) boot partition: an SD card for a CM5 Lite, or the eMMC
# of a CM5 mounted over rpiboot. See README.md.
#
# Needs: ~/zephyrproject (Zephyr v4.5.0, Python 3.12 venv), ~/zephyr-sdk-1.0.1
# with aarch64-zephyr-elf. Idempotent.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
WS="${ZEPHYR_WS:-$HOME/zephyrproject}"
export ZEPHYR_SDK_INSTALL_DIR="${ZEPHYR_SDK_INSTALL_DIR:-$HOME/zephyr-sdk-1.0.1}"
CARD="$HERE/card"
BUILD="$HERE/build"

# Pinned Raspberry Pi firmware commit for the device trees (boot/ dir).
FW_SHA=d86e09bf2ee80b969a42a6145f20255049e2506e
DTBS="bcm2712-rpi-cm5-cm5io.dtb bcm2712-rpi-cm5l-cm5io.dtb bcm2712-rpi-5-b.dtb"

# shellcheck disable=SC1091
. "$WS/.venv/bin/activate"
export ZEPHYR_BASE="$WS/zephyr"

build() { # $1 board target, $2 build dir, then extra CMake args
  local board="$1" dir="$2"; shift 2
  west build -p always -b "$board" -d "$dir" "$HERE" -- ${@+"$@"} >"$dir.log" 2>&1 \
    || { echo "BUILD FAILED: $board (see $dir.log)"; tail -20 "$dir.log"; exit 1; }
}

mkdir -p "$BUILD" "$CARD"
# Console on RP1 UART0 = GPIO14 (TX) / GPIO15 (RX), pins 8/10 of the 40-pin header; own GPS on RP1 UART4,
# GPIO12/13 (app.overlay).
build rpi_5/bcm2712/swd "$BUILD/rp1_uart0"
# Console on the BCM2712 debug UART (uart10) — the Pi 5's 3-pin JST port.
# Own GPS on GPIO14/15 (RP1 UART0), as the AeroNode carrier wires it.
build rpi_5/bcm2712     "$BUILD/uart10" -DEXTRA_DTC_OVERLAY_FILE="$HERE/gps-on-gpio14.overlay"

cp "$BUILD/rp1_uart0/zephyr/zephyr.bin" "$CARD/zephyr.bin"
cp "$BUILD/uart10/zephyr/zephyr.bin"    "$CARD/zephyr-uart10.bin"

for d in $DTBS; do
  [ -f "$CARD/$d" ] || curl -fsSL -o "$CARD/$d" \
    "https://raw.githubusercontent.com/raspberrypi/firmware/$FW_SHA/boot/$d"
done
# Verify the device trees against the committed hashes (fail loudly on drift).
( cd "$CARD" && shasum -a 256 -c "$HERE/dtb.sha256" )

cat >"$CARD/config.txt" <<'EOF'
# AeroNode CM5 first light — Zephyr
# zephyr.bin        : console on RP1 UART0, GPIO14/15 (header pins 8/10), 115200 8N1
# zephyr-uart10.bin : console on the BCM2712 debug UART — swap the kernel= line to try it
kernel=zephyr.bin
enable_uart=1
uart_2ndstage=1
EOF

echo
echo "Card files in $CARD:"
ls -l "$CARD"
( cd "$CARD" && shasum -a 256 zephyr.bin zephyr-uart10.bin )
