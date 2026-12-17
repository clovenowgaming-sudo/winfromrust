#!/usr/bin/env bash
# Headless boot test: boot the ISO, capture COM1 serial output,
# and fail unless the kernel printed its WINFROMRUST_BOOT_OK marker
# (which is only emitted after the Rust window manager initialised).
set -uo pipefail

ISO="${1:-dist/winfromrust.iso}"
LOG="build/serial.log"
mkdir -p build
rm -f "$LOG"

timeout 20 qemu-system-i386 \
    -cdrom "$ISO" \
    -boot d \
    -m 128 \
    -display none \
    -nic user,model=e1000 \
    -serial "file:$LOG" \
    -monitor none \
    || true

echo "----- serial.log -----"
cat "$LOG" 2>/dev/null || true
echo "----------------------"

if grep -q "WINFROMRUST_BOOT_OK" "$LOG"; then
    echo "SMOKE TEST PASSED: WinFromRust booted to the Rust desktop"
else
    echo "SMOKE TEST FAILED: boot marker not found in serial log" >&2
    exit 1
fi
