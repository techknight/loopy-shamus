#!/bin/bash
#
# Launch LoopyMSE with a ROM, from WSL (via Windows interop) or Linux.
#
# The emulator is the LoopyMSE-mouse build in ../../LoopyMSE-mouse relative to
# this script: LoopyMSE.exe (or a native LoopyMSE binary) with loopymse.ini and
# the two BIOS images hd6437021.lsi302 and hn62434fa.lsi352 beside it. Set
# LOOPYMSE_PATH to use a copy elsewhere. Neither the emulator nor the BIOS is
# part of this repository.
#
# Usage: scripts/run-emu.sh LoopyShamus.bin
#
set -e

ROM="${1:?usage: run-emu.sh <rom.bin>}"
DIR="${LOOPYMSE_PATH:-$(cd "$(dirname "$0")/../.." && pwd)/LoopyMSE-mouse}"

BIOS=hd6437021.lsi302
SBIOS=hn62434fa.lsi352

if [ ! -d "$DIR" ]; then
    echo "LOOPYMSE_PATH '$DIR' not found" >&2
    exit 1
fi

# Only one project may run LoopyMSE at a time (G:\Locks\README.md). The lock
# is kept for the next run; release it when the emulator work is over.
if command -v powershell.exe > /dev/null \
   && powershell.exe -NoProfile -Command "Test-Path 'G:\\Locks\\loopymse-lock.ps1'" \
      | grep -q True; then
    if ! powershell.exe -NoProfile -File 'G:\Locks\loopymse-lock.ps1' acquire \
         -Owner LoopyShamus > /dev/null; then
        echo "LoopyMSE lock is held by another project; not starting the emulator." >&2
        exit 3
    fi
fi

ROM_ABS="$(realpath "$ROM")"
cd "$DIR"

# The ROM is the only positional argument; --verbose enables the serial and
# trace-register logging the tools read.
if [ -f ./LoopyMSE.exe ]; then
    exec ./LoopyMSE.exe "$(wslpath -w "$ROM_ABS" 2>/dev/null || echo "$ROM_ABS")" \
        --bios "$BIOS" --sound_bios "$SBIOS" --verbose
elif [ -x ./LoopyMSE ]; then
    exec ./LoopyMSE "$ROM_ABS" --bios "$BIOS" --sound_bios "$SBIOS" --verbose
else
    echo "No LoopyMSE executable found in $DIR" >&2
    exit 1
fi
