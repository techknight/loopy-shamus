#!/bin/bash
# Shamus for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Everything that must be green before a commit: the host suites over the
# game core under the sanitisers; all 32 rooms against their golden hashes;
# a test build of the ROM (its link checks where the hot code runs from,
# tools/ramcheck.py); and the guard against cartridge-derived bytes in the
# tree. Needs the cartridge and character ROM, as a build does.
#
# Usage: scripts/check.sh
#
set -e
SRC="$(cd "$(dirname "$0")/.." && pwd)"
cd "$SRC"
MAKE="$(command -v gmake || command -v make)"   # GNU make; gmake on macOS

echo "== generated headers"
"$MAKE" -s gen

echo "== host suites"
"$MAKE" -s -f Makefile.host check

echo "== golden rooms"
"$MAKE" -s -f Makefile.host golden

# Named as a target, so it is a test build and release/ is left alone,
# with the same switches as a release build (nothing to rebuild after).
echo "== ROM build"
bash scripts/build.sh rom >/dev/null

echo "== tree guard"
bash scripts/hooks/pre-commit --all

echo "== check.sh: all green"
