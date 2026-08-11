#!/bin/bash
#
# Launch LoopyMSE with a ROM, from WSL (via Windows interop) or Linux.
#
# LoopyMSE and the Casio Loopy BIOS are not part of this repository. Set
# LOOPYMSE_PATH to a folder containing Rupi.exe (or LoopyMSE), plus the two
# BIOS images hd6437021.lsi302 and hn62434fa.lsi352.
#
# Usage: scripts/run-emu.sh LoopyCirclePop.bin
#
set -e

ROM="${1:?usage: run-emu.sh <rom.bin>}"
DIR="${LOOPYMSE_PATH:-/mnt/g/LoopySopwith/LoopyMSE}"

BIOS=hd6437021.lsi302
SBIOS=hn62434fa.lsi352

if [ ! -d "$DIR" ]; then
    echo "LOOPYMSE_PATH '$DIR' not found" >&2
    exit 1
fi

ROM_ABS="$(realpath "$ROM")"
cd "$DIR"

if [ -x ./Rupi.exe ] || [ -f ./Rupi.exe ]; then
    exec ./Rupi.exe "$(wslpath -w "$ROM_ABS" 2>/dev/null || echo "$ROM_ABS")" "$BIOS" "$SBIOS"
elif [ -x ./LoopyMSE ]; then
    exec ./LoopyMSE "$ROM_ABS" "$BIOS" "$SBIOS"
else
    echo "No emulator executable found in $DIR" >&2
    exit 1
fi
