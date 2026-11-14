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
#   With no arguments it is a release build, and also fills release/.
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

# GNU make; on macOS that is Homebrew's gmake.
MAKE="$(command -v gmake || command -v make)"

# Extract the cartridge assets first, here in the source tree, because this is
# where vic20/ is reachable. The generated headers then travel with the copy.
"$MAKE" -C "$SRC" gen

case "$SRC" in
    /mnt/*)
        WORK="$HOME/.cache/loopy-shamus-build"
        mkdir -p "$WORK"
        # --delete, so a source file renamed or removed here does not go on
        # being compiled there (the Makefile takes its sources by wildcard).
        # obj/ is excluded, which also protects it from the delete: it is
        # what makes an incremental build incremental.
        rsync -a --delete --exclude obj/ --exclude build/ --exclude '.git/' \
              --exclude release/ \
              --exclude '*.bin' --exclude '*.elf' --exclude '*.sav' \
              --exclude shamushost --exclude '__pycache__/' \
              "$SRC/" "$WORK/"
        "$MAKE" -C "$WORK" WONDERFUL_TOOLCHAIN="$WF" "$@"
        mkdir -p "$SRC/obj"
        for f in LoopyShamus.bin LoopyShamus-little-endian.bin obj/LoopyShamus.elf; do
            [ -f "$WORK/$f" ] && cp "$WORK/$f" "$SRC/$f"
        done
        ;;
    *)
        "$MAKE" -C "$SRC" WONDERFUL_TOOLCHAIN="$WF" "$@"
        ;;
esac

# A plain release build (no arguments) also files its ROM under release/
# by the No-Intro convention, the version from the newest v* tag (the one
# the splash shows): the native image, and the little-endian one of the
# same name in release/LittleEndian-for-MAME/. The title and region are the
# No-Intro name of the cartridge it is built from. Builds with any switch
# are test builds and leave release/ alone.
[ "$#" -eq 0 ] || exit 0
TITLE="Shamus (Japan, USA) (En)"
VER="$(sed -n 's/^#define SHAMUS_VERSION "\(.*\)"$/\1/p' "$SRC/src/shamus_version.h")"
[ -n "$VER" ] || VER=v0.0
NAME="$TITLE ($VER) (Aftermarket) (Unl).bin"
LE="$SRC/release/LittleEndian-for-MAME"
mkdir -p "$LE"
# An older version's copies go, each by its name, so the folder holds one.
for f in "$SRC/release/$TITLE (v"*") (Aftermarket) (Unl).bin" \
         "$LE/$TITLE (v"*") (Aftermarket) (Unl).bin"; do
    if [ -f "$f" ] && [ "$(basename "$f")" != "$NAME" ]; then
        rm -f -- "$f"
        echo "removed the older $f"
    fi
done
cp "$SRC/LoopyShamus.bin" "$SRC/release/$NAME"
cp "$SRC/LoopyShamus-little-endian.bin" "$LE/$NAME"
echo "release/$NAME (and release/LittleEndian-for-MAME/)"
