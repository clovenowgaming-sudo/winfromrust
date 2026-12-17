#!/usr/bin/env bash
# Boot the ISO in QEMU with a window. Serial boot log goes to stdio.
set -euo pipefail

ISO="${1:-dist/winfromrust.iso}"
QEMU_SYSTEM="${QEMU_SYSTEM:-qemu-system-i386}"

exec "$QEMU_SYSTEM" \
    -cdrom "$ISO" \
    -boot d \
    -m 128 \
    -vga std \
    -nic user,model=e1000 \
    -serial stdio
