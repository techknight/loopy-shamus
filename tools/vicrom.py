#!/usr/bin/env python3
"""Shared access to the VIC-20 Shamus cartridge image.

The cartridge is not part of this repository and never may be. Supply it at
build time; every tool here verifies it by hash before reading a byte, so a
wrong or truncated dump fails loudly instead of producing subtly wrong assets.

The image is an 8 KiB VIC-20 autostart cartridge mapped at $A000-$BFFF. Its
header is three fields at the very start: the cold-start vector, the NMI
vector, and the five-byte "A0CBM" signature that makes the machine jump into
the cartridge on reset.
"""

import hashlib
import os
import sys

ROM_BASE = 0xA000
ROM_SIZE = 0x2000
ROM_END = ROM_BASE + ROM_SIZE  # exclusive

ROM_MD5 = "bb60cc27b5cabb90b41cf3827b295291"
ROM_SHA1 = "e8ac7374bd5292edec15848660c64dcc3c748642"

# The cartridge autostart signature at offset $0004: "A0" in ASCII followed by
# "CBM" in shifted PETSCII.
CART_SIGNATURE = bytes([0x41, 0x30, 0xC3, 0xC2, 0xCD])

# Where the image is looked for: ../vic20 beside the repository. The No-Intro
# name is tried first, then every other file there by hash, so a dump saved
# under another name is found as well.
VIC_DIR = os.path.join(
    os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
    os.pardir,
    "vic20",
)
ROM_NAME = "Shamus (Japan, USA) (En).a0"
DEFAULT_ROM = os.path.join(VIC_DIR, ROM_NAME)

# A VIC-20 cartridge is also commonly kept as a .prg: the same 8 KB behind
# the two-byte load address, $A000 little-endian.
PRG_HEADER = bytes([0x00, 0xA0])


class RomError(Exception):
    pass


class Rom:
    """The cartridge image, addressed by 6502 address rather than file offset.

    Every tool in this directory quotes addresses the way the disassembly and
    the original code do ($B6C0, not 0x16C0), so indexing is by address
    throughout and the file-offset arithmetic lives here alone.
    """

    def __init__(self, data):
        if len(data) != ROM_SIZE:
            raise RomError(
                "expected a %d-byte image, got %d bytes" % (ROM_SIZE, len(data))
            )
        self.data = data

        md5 = hashlib.md5(data).hexdigest()
        sha1 = hashlib.sha1(data).hexdigest()
        if md5 != ROM_MD5 or sha1 != ROM_SHA1:
            raise RomError(
                "image does not match the expected dump\n"
                "  expected md5  %s\n  got           %s\n"
                "  expected sha1 %s\n  got           %s"
                % (ROM_MD5, md5, ROM_SHA1, sha1)
            )

        if data[4:9] != CART_SIGNATURE:
            raise RomError("missing A0CBM autostart signature at $A004")

    # -- header ------------------------------------------------------------

    @property
    def cold_start(self):
        """The address the machine jumps to on reset ($A009)."""
        return self.word(ROM_BASE + 0)

    @property
    def nmi_vector(self):
        return self.word(ROM_BASE + 2)

    # -- addressed access --------------------------------------------------

    def byte(self, addr):
        return self.data[self._offset(addr)]

    def word(self, addr):
        """Read a little-endian 16-bit value, as the 6502 stores addresses."""
        lo = self.byte(addr)
        hi = self.byte(addr + 1)
        return lo | (hi << 8)

    def slice(self, addr, length):
        start = self._offset(addr)
        end = start + length
        if end > ROM_SIZE:
            raise RomError("read of %d bytes at $%04X runs past the end of ROM"
                           % (length, addr))
        return self.data[start:end]

    def split_pointers(self, hi_addr, lo_addr, count):
        """Read a 6502 split pointer table.

        The 6502 has no 16-bit load, so address tables are conventionally kept
        as separate high-byte and low-byte arrays indexed by the same register.
        Shamus uses this for its animation frame tables.
        """
        his = self.slice(hi_addr, count)
        los = self.slice(lo_addr, count)
        return [(his[i] << 8) | los[i] for i in range(count)]

    @staticmethod
    def _offset(addr):
        if not (ROM_BASE <= addr < ROM_END):
            raise RomError("address $%04X is outside the cartridge" % addr)
        return addr - ROM_BASE


def _image(data):
    """The 8 KB block from a raw image or a .prg; None for anything else."""
    if len(data) == ROM_SIZE:
        return data
    if len(data) == ROM_SIZE + 2 and data[:2] == PRG_HEADER:
        return data[2:]
    return None


def _matches(data):
    return data is not None and hashlib.sha1(data).hexdigest() == ROM_SHA1


def load(path=None):
    """Find and load the cartridge image.

    An explicit path (--rom, then $SHAMUS_ROM) is used as given, and a
    wrong dump there is reported hash by hash. Otherwise ../vic20 is
    searched: the No-Intro name first, then any file in it that matches by
    hash, raw or as a .prg.
    """
    path = path or os.environ.get("SHAMUS_ROM")
    if path:
        if not os.path.isfile(path):
            raise RomError("cartridge image not found: %s" % path)
        with open(path, "rb") as f:
            raw = f.read()
        data = _image(raw)
        return Rom(data if data is not None else raw)

    candidates = [DEFAULT_ROM]
    if os.path.isdir(VIC_DIR):
        candidates += sorted(
            os.path.join(VIC_DIR, n) for n in os.listdir(VIC_DIR)
            if os.path.join(VIC_DIR, n) != DEFAULT_ROM)
    tried = []
    for c in candidates:
        if not os.path.isfile(c) or os.path.getsize(c) not in (ROM_SIZE, ROM_SIZE + 2):
            continue
        with open(c, "rb") as f:
            data = _image(f.read())
        if _matches(data):
            return Rom(data)
        tried.append(os.path.basename(c))

    raise RomError(
        "the Shamus cartridge image was not found in %s\n"
        "  wanted: the VIC-20 cartridge, Japan/USA release, the 8 KB $A000 block\n"
        "          (raw, or as a .prg with its load address), sha1 %s\n"
        "  put it there under any name, or point SHAMUS_ROM (or --rom) at it%s"
        % (os.path.normpath(VIC_DIR), ROM_SHA1,
           ("\n  checked, but not this dump: " + ", ".join(tried)) if tried else ""))


# ---------------------------------------------------------------------------
# Text
# ---------------------------------------------------------------------------

def screen_code_to_ascii(code):
    """Decode one Shamus character code.

    Screen codes are not PETSCII -- they are the character generator's own
    indices, which is what gets poked into screen RAM. Shamus stores its
    on-screen text pre-encoded this way so that displaying it is a copy rather
    than a conversion.

    Shamus reprograms the VIC for 8x16 cells, which caps the character set at
    128 glyphs, and it builds that set in RAM at $1000 from the VIC's
    **lowercase/uppercase** character bank -- the second half of the character
    generator ROM, at $8800, not the default uppercase/graphics bank at $8000.

    That bank is mixed case:

      $01-$1A  lowercase a-z
      $41-$5A  uppercase A-Z

    which is why text appears to use "two alphabets". It does not: "Shamus" is
    stored as $53 $08 $01 $0D $15 $13, an uppercase S followed by lowercase
    "hamus". Decoding both ranges as capitals yields SHAMUS, which is wrong --
    the game's text is mixed case throughout ("Robo-Droid", "Spiral Drones",
    "by Tom Griner", "(c)1983").

    Verified against the character ROM itself; see tools/vicchar.py.
    """
    code &= 0x7F  # bit 7 is the reverse-video flag, not part of the character

    if code == 0x00:
        return "@"
    if 0x01 <= code <= 0x1A:
        return chr(ord("a") + code - 1)   # lowercase
    if code == 0x1B:
        return "["
    if code == 0x1C:
        return "£"  # pound sign
    if code == 0x1D:
        return "]"
    if code == 0x1E:
        return "↑"  # up arrow
    if code == 0x1F:
        return "←"  # left arrow
    if 0x20 <= code <= 0x3F:
        return chr(code)  # space, punctuation and digits map straight across
    if 0x41 <= code <= 0x5A:
        return chr(code)  # uppercase A-Z, at their ASCII positions
    return "."


def decode_screen_codes(data):
    return "".join(screen_code_to_ascii(b) for b in data)


def main(argv):
    """Print a summary of the cartridge, as a self-test for this module."""
    try:
        rom = load(argv[1] if len(argv) > 1 else None)
    except RomError as e:
        print("error: %s" % e, file=sys.stderr)
        return 1

    print("Shamus (VIC-20) cartridge")
    print("  size         %d bytes at $%04X-$%04X" % (ROM_SIZE, ROM_BASE, ROM_END - 1))
    print("  md5          %s" % ROM_MD5)
    print("  autostart    A0CBM signature present")
    print("  cold start   $%04X" % rom.cold_start)
    print("  NMI vector   $%04X" % rom.nmi_vector)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
