#!/usr/bin/env bash
#
# run-qemu.sh - Headless TinyUF2 bring-up on the QEMU mimxrt1170-evk machine.
#
# Builds (if needed) the QEMU_SIM variant of TinyUF2 for imxrt1170_evk, then
# boots it on the prebuilt custom QEMU and captures:
#   - the LPUART1 console            -> $LOGDIR/serial.log
#   - the unimplemented/guest-error  -> $LOGDIR/unimp.log   (-d unimp,guest_errors)
#   - the USB controller reg trace   -> $LOGDIR/usbtrace.log (EHCI opreg/portsc)
#
# Why the extra "-device loader,cpu-num=0,addr=<entry>":
#   The board model resets the CM7 with init-nsvtor = 0x30000000 (FlexSPI XIP
#   window), expecting an XIP image whose vector table lives there. TinyUF2 is a
#   RAM image: its vector table/entry are in OCRAM (~0x2024e000 / entry in
#   .text). With nothing at 0x30000000 the reset reads SP=PC=0 and the core
#   locks up. The NXP Reset_Handler sets its own MSP and VTOR, so we only need
#   the CPU to *start* at the ELF entry -- the generic loader's cpu-num PC
#   override (applied after the CPU reset) does exactly that, no QEMU edits.
#
# Usage:
#   ./run-qemu.sh [seconds]      # default 8s, then QEMU is killed (fw loops fwd)
#
# Env overrides:
#   QEMU   path to qemu-system-arm  (default: the repo's prebuilt binary)
#   GCC    path to arm-none-eabi-gcc bin dir (default: /Applications/ARM_10/bin)
#   BUILD  build dir                 (default: <port>/build-qemu)
#   NOBUILD=1  skip the cmake build step (just run an existing ELF)
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PORT_DIR="$(cd "$HERE/.." && pwd)"                 # ports/mimxrt10xx
TOP="$(cd "$PORT_DIR/../.." && pwd)"               # tinyuf2 repo root

SECONDS_TO_RUN="${1:-8}"
GCC_BIN="${GCC:-/Applications/ARM_10/bin}"
QEMU="${QEMU:-$TOP/../qemu/build/qemu-system-arm}"
BUILD="${BUILD:-$PORT_DIR/build-qemu}"
LOGDIR="${LOGDIR:-/tmp/uf2_qemu}"
ELF="$BUILD/tinyuf2.elf"

export PATH="$GCC_BIN:$PATH"
mkdir -p "$LOGDIR"

if [[ "${NOBUILD:-0}" != "1" ]]; then
  echo ">> Configuring + building QEMU_SIM variant in $BUILD"
  cmake -B "$BUILD" -G Ninja -S "$PORT_DIR" \
    -DBOARD=imxrt1170_evk -DTOOLCHAIN=gcc -DCMAKE_BUILD_TYPE=MinSizeRel \
    -DQEMU_SIM=1 -DCMAKE_C_COMPILER="$GCC_BIN/arm-none-eabi-gcc" >/dev/null
  cmake --build "$BUILD" --target tinyuf2 >/dev/null
fi

[[ -f "$ELF" ]] || { echo "ERROR: $ELF not found"; exit 1; }

ENTRY="0x$(arm-none-eabi-readelf -h "$ELF" | awk '/Entry point/{print $NF}' | sed 's/0x//')"
echo ">> ELF   : $ELF"
echo ">> Entry : $ENTRY"
echo ">> QEMU  : $QEMU"
echo ">> Run   : ${SECONDS_TO_RUN}s (firmware loops forever once it reaches main)"

# timeout returns 124 when it kills the still-running (== healthy) firmware.
timeout "$SECONDS_TO_RUN" "$QEMU" \
  -M mimxrt1170-evk -display none \
  -kernel "$ELF" \
  -device loader,cpu-num=0,addr="$ENTRY" \
  -serial file:"$LOGDIR/serial.log" \
  -d unimp,guest_errors -D "$LOGDIR/unimp.log" \
  --trace 'usb_ehci_opreg_read'  --trace 'usb_ehci_opreg_write' \
  --trace 'usb_ehci_portsc_read' --trace 'usb_ehci_portsc_write' \
  --trace 'usb_ehci_reset' \
  -no-reboot > "$LOGDIR/usbtrace.log" 2>&1 || true

echo
echo "===================== LPUART1 console (serial.log) ====================="
cat "$LOGDIR/serial.log" 2>/dev/null || echo "(no serial output)"
echo "========================================================================"
echo ">> logs: $LOGDIR/{serial,unimp,usbtrace}.log"
