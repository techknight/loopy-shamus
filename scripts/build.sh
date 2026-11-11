#!/bin/bash
#
# Build the ROM.
#
# Locates the Wonderful Toolchain in either of the two places it normally
# lives, then builds. When the source tree is on a Windows drive (/mnt/...),
# the build runs against a WSL-native copy instead: drvfs is slow enough that
# copying the tree twice is still faster than compiling on it, by a wide
# margin.
#
# Usage: scripts/build.sh [make args...]
#
set -e

for d in /opt/wonderful "$HOME/wonderful"; do
    if [ -x "$d/toolchain/gcc-sh-elf/bin/sh-elf-gcc" ]; then
        WF="$d"
        break
    fi
done

if [ -z "$WF" ]; then
    echo "Wonderful Toolchain not found in /opt/wonderful or \$HOME/wonderful." >&2
    echo "Run scripts/setup-toolchain.sh first." >&2
    exit 1
fi

SRC="$(cd "$(dirname "$0")/.." && pwd)"

# Extract the cartridge assets first, here in the source tree, because this is
# where vic20/ is reachable. The generated headers then travel with the copy.
make -C "$SRC" gen

case "$SRC" in
    /mnt/*)
        WORK="$HOME/.cache/loopy-shamus-build"
        mkdir -p "$WORK"
        # --delete, so a source file renamed or removed here does not go on
        # being compiled there (the Makefile takes its sources by wildcard).
        # obj/ is excluded, which also protects it from the delete: it is
        # what makes an incremental build incremental.
        rsync -a --delete --exclude obj/ --exclude build/ --exclude '.git/' \
              --exclude '*.bin' --exclude '*.elf' --exclude '*.sav' \
              --exclude shamushost --exclude '__pycache__/' \
              "$SRC/" "$WORK/"
        make -C "$WORK" WONDERFUL_TOOLCHAIN="$WF" "$@"
        for f in LoopyShamus.bin LoopyShamus-byteswapped.bin LoopyShamus.elf; do
            [ -f "$WORK/$f" ] && cp "$WORK/$f" "$SRC/$f"
        done
        ;;
    *)
        make -C "$SRC" WONDERFUL_TOOLCHAIN="$WF" "$@"
        ;;
esac
