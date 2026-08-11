#!/usr/bin/env python3
"""A 6502 disassembler for the Shamus cartridge.

Recursive-descent rather than linear sweep. A linear disassembler run over a
ROM with data interleaved in it desynchronises the moment it walks into a
table, and then produces confident nonsense for the next several hundred bytes
-- which is worse than producing nothing, because it reads as code.

This one starts from known entry points and follows control flow, so a byte is
only ever disassembled if something actually reaches it. What is left over is,
by construction, either data or code reached in a way the tracer could not
see (a computed jump, or a table of addresses pushed onto the stack). Both are
interesting; the report calls out the gaps.

Entry points come from the cartridge header and from what the header's stub
does: $A009 is the cold-start vector, and it ends with JSR $B55C then JMP
$B951.

Usage:
    python3 tools/dis6502.py --report              # coverage summary
    python3 tools/dis6502.py --listing             # annotated disassembly
    python3 tools/dis6502.py --listing --from A700 --to A7D0
    python3 tools/dis6502.py --xref B55C           # who calls this
"""

import argparse
import sys
from collections import defaultdict

import vicrom

# ---------------------------------------------------------------------------
# Instruction table
# ---------------------------------------------------------------------------

IMP, ACC, IMM, ZP, ZPX, ZPY, ABS, ABX, ABY, IND, IZX, IZY, REL = range(13)

# Operand byte count by addressing mode, excluding the opcode itself.
MODE_LEN = {
    IMP: 0, ACC: 0, IMM: 1, ZP: 1, ZPX: 1, ZPY: 1,
    ABS: 2, ABX: 2, ABY: 2, IND: 2, IZX: 1, IZY: 1, REL: 1,
}

MODE_FMT = {
    IMP: "",
    ACC: "A",
    IMM: "#${:02X}",
    ZP: "${:02X}",
    ZPX: "${:02X},X",
    ZPY: "${:02X},Y",
    ABS: "${:04X}",
    ABX: "${:04X},X",
    ABY: "${:04X},Y",
    IND: "(${:04X})",
    IZX: "(${:02X},X)",
    IZY: "(${:02X}),Y",
    REL: "${:04X}",
}

# opcode -> (mnemonic, mode). Documented NMOS 6502 opcodes only; anything not
# in here is treated as data, which is the safe direction to be wrong in.
OPCODES = {
    0x00: ("BRK", IMP), 0x01: ("ORA", IZX), 0x05: ("ORA", ZP),  0x06: ("ASL", ZP),
    0x08: ("PHP", IMP), 0x09: ("ORA", IMM), 0x0A: ("ASL", ACC), 0x0D: ("ORA", ABS),
    0x0E: ("ASL", ABS), 0x10: ("BPL", REL), 0x11: ("ORA", IZY), 0x15: ("ORA", ZPX),
    0x16: ("ASL", ZPX), 0x18: ("CLC", IMP), 0x19: ("ORA", ABY), 0x1D: ("ORA", ABX),
    0x1E: ("ASL", ABX), 0x20: ("JSR", ABS), 0x21: ("AND", IZX), 0x24: ("BIT", ZP),
    0x25: ("AND", ZP),  0x26: ("ROL", ZP),  0x28: ("PLP", IMP), 0x29: ("AND", IMM),
    0x2A: ("ROL", ACC), 0x2C: ("BIT", ABS), 0x2D: ("AND", ABS), 0x2E: ("ROL", ABS),
    0x30: ("BMI", REL), 0x31: ("AND", IZY), 0x35: ("AND", ZPX), 0x36: ("ROL", ZPX),
    0x38: ("SEC", IMP), 0x39: ("AND", ABY), 0x3D: ("AND", ABX), 0x3E: ("ROL", ABX),
    0x40: ("RTI", IMP), 0x41: ("EOR", IZX), 0x45: ("EOR", ZP),  0x46: ("LSR", ZP),
    0x48: ("PHA", IMP), 0x49: ("EOR", IMM), 0x4A: ("LSR", ACC), 0x4C: ("JMP", ABS),
    0x4D: ("EOR", ABS), 0x4E: ("LSR", ABS), 0x50: ("BVC", REL), 0x51: ("EOR", IZY),
    0x55: ("EOR", ZPX), 0x56: ("LSR", ZPX), 0x58: ("CLI", IMP), 0x59: ("EOR", ABY),
    0x5D: ("EOR", ABX), 0x5E: ("LSR", ABX), 0x60: ("RTS", IMP), 0x61: ("ADC", IZX),
    0x65: ("ADC", ZP),  0x66: ("ROR", ZP),  0x68: ("PLA", IMP), 0x69: ("ADC", IMM),
    0x6A: ("ROR", ACC), 0x6C: ("JMP", IND), 0x6D: ("ADC", ABS), 0x6E: ("ROR", ABS),
    0x70: ("BVS", REL), 0x71: ("ADC", IZY), 0x75: ("ADC", ZPX), 0x76: ("ROR", ZPX),
    0x78: ("SEI", IMP), 0x79: ("ADC", ABY), 0x7D: ("ADC", ABX), 0x7E: ("ROR", ABX),
    0x81: ("STA", IZX), 0x84: ("STY", ZP),  0x85: ("STA", ZP),  0x86: ("STX", ZP),
    0x88: ("DEY", IMP), 0x8A: ("TXA", IMP), 0x8C: ("STY", ABS), 0x8D: ("STA", ABS),
    0x8E: ("STX", ABS), 0x90: ("BCC", REL), 0x91: ("STA", IZY), 0x94: ("STY", ZPX),
    0x95: ("STA", ZPX), 0x96: ("STX", ZPY), 0x98: ("TYA", IMP), 0x99: ("STA", ABY),
    0x9A: ("TXS", IMP), 0x9D: ("STA", ABX), 0xA0: ("LDY", IMM), 0xA1: ("LDA", IZX),
    0xA2: ("LDX", IMM), 0xA4: ("LDY", ZP),  0xA5: ("LDA", ZP),  0xA6: ("LDX", ZP),
    0xA8: ("TAY", IMP), 0xA9: ("LDA", IMM), 0xAA: ("TAX", IMP), 0xAC: ("LDY", ABS),
    0xAD: ("LDA", ABS), 0xAE: ("LDX", ABS), 0xB0: ("BCS", REL), 0xB1: ("LDA", IZY),
    0xB4: ("LDY", ZPX), 0xB5: ("LDA", ZPX), 0xB6: ("LDX", ZPY), 0xB8: ("CLV", IMP),
    0xB9: ("LDA", ABY), 0xBA: ("TSX", IMP), 0xBC: ("LDY", ABX), 0xBD: ("LDA", ABX),
    0xBE: ("LDX", ABY), 0xC0: ("CPY", IMM), 0xC1: ("CMP", IZX), 0xC4: ("CPY", ZP),
    0xC5: ("CMP", ZP),  0xC6: ("DEC", ZP),  0xC8: ("INY", IMP), 0xC9: ("CMP", IMM),
    0xCA: ("DEX", IMP), 0xCC: ("CPY", ABS), 0xCD: ("CMP", ABS), 0xCE: ("DEC", ABS),
    0xD0: ("BNE", REL), 0xD1: ("CMP", IZY), 0xD5: ("CMP", ZPX), 0xD6: ("DEC", ZPX),
    0xD8: ("CLD", IMP), 0xD9: ("CMP", ABY), 0xDD: ("CMP", ABX), 0xDE: ("DEC", ABX),
    0xE0: ("CPX", IMM), 0xE1: ("SBC", IZX), 0xE4: ("CPX", ZP),  0xE5: ("SBC", ZP),
    0xE6: ("INC", ZP),  0xE8: ("INX", IMP), 0xE9: ("SBC", IMM), 0xEA: ("NOP", IMP),
    0xEC: ("CPX", ABS), 0xED: ("SBC", ABS), 0xEE: ("INC", ABS), 0xF0: ("BEQ", REL),
    0xF1: ("SBC", IZY), 0xF5: ("SBC", ZPX), 0xF6: ("INC", ZPX), 0xF8: ("SED", IMP),
    0xF9: ("SBC", ABY), 0xFD: ("SBC", ABX), 0xFE: ("INC", ABX),
}

BRANCHES = {"BPL", "BMI", "BVC", "BVS", "BCC", "BCS", "BNE", "BEQ"}
# Instructions after which execution does not fall through.
TERMINAL = {"JMP", "RTS", "RTI", "BRK"}

# ---------------------------------------------------------------------------
# Known locations
# ---------------------------------------------------------------------------

# Hardware and KERNAL addresses worth naming in the listing. Anything outside
# the cartridge is either a register, RAM, or a KERNAL entry point, and saying
# which turns an address into a fact.
SYMBOLS = {
    0x0000: "ZP_00", 0x0001: "ZP_01",
    0x0200: "SCREEN_RAM",
    0x1000: "CHARSET_RAM",
    0x9000: "VIC_HORIZ_ORIGIN", 0x9001: "VIC_VERT_ORIGIN",
    0x9002: "VIC_COLS", 0x9003: "VIC_ROWS", 0x9004: "VIC_RASTER",
    0x9005: "VIC_CHARGEN", 0x9006: "VIC_LIGHTPEN_X", 0x9007: "VIC_LIGHTPEN_Y",
    0x9008: "VIC_PADDLE_X", 0x9009: "VIC_PADDLE_Y",
    0x900A: "VIC_OSC1", 0x900B: "VIC_OSC2", 0x900C: "VIC_OSC3",
    0x900D: "VIC_NOISE", 0x900E: "VIC_AUXCOL_VOL", 0x900F: "VIC_SCRCOL",
    0x9110: "VIA1_PORTB", 0x9111: "VIA1_PORTA",
    0x9112: "VIA1_DDRB", 0x9113: "VIA1_DDRA",
    0x911F: "VIA1_PCR", 0x9120: "VIA2_PORTB", 0x9121: "VIA2_PORTA",
    0x9122: "VIA2_DDRB", 0x9123: "VIA2_DDRA",
    0x9600: "COLOUR_RAM",
    0xFDF9: "KERNAL_IOINIT",
    0xFF56: "KERNAL_NMI",
    0xFF5B: "KERNAL_NMI_DISABLE",
}

# Entry points. The first two come out of the cartridge header; the rest are
# what the cold-start stub transfers to.
def default_entries(rom):
    return [
        (rom.cold_start, "cold_start"),
        (0xB55C, "vic_video_init"),
        (0xB951, "main"),
    ]


class Disassembly:
    def __init__(self, rom):
        self.rom = rom
        self.insns = {}            # addr -> (mnemonic, mode, operand, length)
        self.labels = {}           # addr -> name
        self.callers = defaultdict(set)   # target -> {caller addr}
        self.reached = set()       # every byte covered by an instruction
        self.unresolved = []       # (addr, why)

    # -- tracing -----------------------------------------------------------

    def trace(self, entries):
        for addr, name in entries:
            self.labels[addr] = name

        work = [a for a, _ in entries]
        seen = set()

        while work:
            addr = work.pop()
            while True:
                if addr in seen:
                    break
                if not (vicrom.ROM_BASE <= addr < vicrom.ROM_END):
                    self.unresolved.append((addr, "outside cartridge"))
                    break

                op = self.rom.byte(addr)
                entry = OPCODES.get(op)
                if entry is None:
                    self.unresolved.append(
                        (addr, "undocumented opcode $%02X" % op))
                    break

                mnem, mode = entry
                length = 1 + MODE_LEN[mode]
                if addr + length > vicrom.ROM_END:
                    self.unresolved.append((addr, "instruction runs off ROM"))
                    break

                operand = self._operand(addr, mode)
                self.insns[addr] = (mnem, mode, operand, length)
                seen.add(addr)
                for i in range(length):
                    self.reached.add(addr + i)

                # Control flow.
                if mnem == "JSR":
                    self.callers[operand].add(addr)
                    self._label(operand, "sub")
                    work.append(operand)
                elif mnem in BRANCHES:
                    self.callers[operand].add(addr)
                    self._label(operand, "loc")
                    work.append(operand)
                elif mnem == "JMP":
                    if mode == ABS:
                        self.callers[operand].add(addr)
                        self._label(operand, "loc")
                        work.append(operand)
                    else:
                        # Indirect jump through a pointer we cannot follow
                        # statically. This is exactly where a linear
                        # disassembler would invent code.
                        self.unresolved.append(
                            (addr, "indirect JMP via $%04X" % operand))

                if mnem in TERMINAL:
                    break
                addr += length

    def _operand(self, addr, mode):
        n = MODE_LEN[mode]
        if n == 0:
            return None
        if mode == REL:
            offset = self.rom.byte(addr + 1)
            if offset >= 0x80:
                offset -= 0x100
            return (addr + 2 + offset) & 0xFFFF
        if n == 1:
            return self.rom.byte(addr + 1)
        return self.rom.word(addr + 1)

    def _label(self, addr, kind):
        if addr in self.labels:
            return
        if vicrom.ROM_BASE <= addr < vicrom.ROM_END:
            self.labels[addr] = "%s_%04X" % (kind, addr)

    # -- output ------------------------------------------------------------

    def name_for(self, addr):
        if addr in self.labels:
            return self.labels[addr]
        if addr in SYMBOLS:
            return SYMBOLS[addr]
        return None

    def format(self, addr):
        mnem, mode, operand, length = self.insns[addr]
        if mode == IMP:
            text = mnem
        elif mode == ACC:
            text = "%s A" % mnem
        else:
            sym = None
            if mode in (ABS, ABX, ABY, IND, REL):
                sym = self.name_for(operand)
            elif mode in (ZP, ZPX, ZPY):
                sym = SYMBOLS.get(operand)
            if sym:
                suffix = {ABX: ",X", ABY: ",Y", ZPX: ",X", ZPY: ",Y"}.get(mode, "")
                if mode == IND:
                    text = "%s (%s)" % (mnem, sym)
                else:
                    text = "%s %s%s" % (mnem, sym, suffix)
            else:
                text = "%s %s" % (mnem, MODE_FMT[mode].format(operand))
        raw = " ".join("%02X" % b for b in self.rom.slice(addr, length))
        return "$%04X  %-8s  %s" % (addr, raw, text)

    def gaps(self):
        """Contiguous stretches never reached by the tracer."""
        out = []
        start = None
        for addr in range(vicrom.ROM_BASE, vicrom.ROM_END):
            if addr not in self.reached:
                if start is None:
                    start = addr
            else:
                if start is not None:
                    out.append((start, addr - 1))
                    start = None
        if start is not None:
            out.append((start, vicrom.ROM_END - 1))
        return out


# ---------------------------------------------------------------------------
# Commands
# ---------------------------------------------------------------------------

# Regions already identified as data, so the coverage report can distinguish
# "not reached because it is data" from "not reached and we do not know why".
KNOWN_DATA = [
    (0xA000, 0xA008, "cartridge header"),
    # Wall segment screen offsets, paired with the four room record bytes,
    # plus the bit masks. $A059 is six entries and runs on into $A05F, which
    # the original relies on. See docs/ROOMS.md.
    (0xA051, 0xA058, "wall segment offsets (record byte 1, vertical)"),
    (0xA059, 0xA05E, "wall segment offsets (record byte 0, vertical)"),
    (0xA05F, 0xA066, "wall segment offsets (record byte 3, horizontal)"),
    (0xA067, 0xA06E, "wall segment offsets (record byte 2, horizontal)"),
    (0xA06F, 0xA076, "bit masks, 80 40 20 10 08 04 02 01"),
    (0xA37A, 0xA388, "level name fragments"),
    # NOT a room table, despite being the obvious candidate for one. It is
    # music: 2-byte note records played by sub_AAA5, terminated by $FF.
    # See docs/EXTRACTION.md.
    (0xA706, 0xA75F, "music: note table"),
    (0xA7D3, 0xA877, "title and item text"),
    (0xAA40, 0xAA5F, "difficulty names"),
    (0xAB26, 0xAB2D, "frame table (4 entries)"),
    (0xAC65, 0xAC6C, "frame table (4 entries)"),
    (0xB29B, 0xB2AA, "frame table (8 entries)"),
    (0xB358, 0xB35F, "frame table (4 entries)"),
    # Split pointer table read by sub_B6B3: high bytes then low bytes, giving
    # $1000 + col * 176 for each of the 22 columns. Verified against that
    # formula for every entry.
    (0xB636, 0xB64B, "column address table, high bytes"),
    (0xB64C, 0xB661, "column address table, low bytes"),
    (0xB6D3, 0xB6E2, "wall glyph: vertical, char $FE"),
    (0xB6E3, 0xB6F2, "wall glyph: horizontal, char $FF"),
    (0xB6F3, 0xB894, "character graphics"),
    (0xB895, 0xB914, "room records, 32 x 4 bytes"),
    # Contiguous with the room table, and shaped exactly like room records.
    # The main loop stops normal progression at 32 ($B985 CMP #$20), so these
    # two are reached some other way -- the Lair, on the strength of the level
    # name fragments at $A37A, but that is inference and not yet confirmed.
    (0xB915, 0xB91C, "two further room records (probably the Lair)"),
    # Indexed by room number at $B00E. Each bit allows one of eight spawn
    # zones; sub_B678 (RNG) picks a zone, retrying until it hits an allowed
    # one, then two more randoms offset from the zone's base coordinates.
    (0xB91D, 0xB93C, "per-room spawn zone masks"),
    (0xB02D, 0xB034, "spawn zone X bases"),
    (0xB035, 0xB03C, "spawn zone Y bases"),
    (0xBA5D, 0xBC9C, "anti-piracy text (dead)"),
    (0xBC9D, 0xBFFF, "$AA filler"),
]


def classify(start, end):
    """Which known data regions overlap this gap."""
    hits = []
    for ds, de, name in KNOWN_DATA:
        if start <= de and end >= ds:
            hits.append(name)
    return hits


def cmd_report(dis):
    total = vicrom.ROM_SIZE
    covered = len(dis.reached)
    print("Coverage from %d entry points" % len(
        [a for a in dis.labels if dis.labels[a] in
         ("cold_start", "vic_video_init", "main")]))
    print("  %d of %d bytes reached as code (%.1f%%)"
          % (covered, total, 100.0 * covered / total))
    print("  %d instructions, %d labels" % (len(dis.insns), len(dis.labels)))

    gaps = dis.gaps()
    unknown = 0
    print("\nUnreached regions: %d" % len(gaps))
    for start, end in gaps:
        size = end - start + 1
        if size < 4:
            continue
        hits = classify(start, end)
        tag = ("  [%s]" % ", ".join(hits)) if hits else "  <-- unidentified"
        if not hits:
            unknown += size
        print("  $%04X-$%04X  %5d bytes%s" % (start, end, size, tag))

    print("\n%d bytes unreached and not accounted for by known data."
          % unknown)

    if dis.unresolved:
        print("\nPoints the tracer could not follow: %d" % len(dis.unresolved))
        shown = defaultdict(list)
        for addr, why in dis.unresolved:
            shown[why.split(" via ")[0].split(" $")[0]].append(addr)
        for why, addrs in sorted(shown.items()):
            sample = ", ".join("$%04X" % a for a in sorted(addrs)[:8])
            more = "" if len(addrs) <= 8 else " (+%d)" % (len(addrs) - 8)
            print("  %-32s %s%s" % (why, sample, more))


def cmd_listing(dis, lo, hi):
    addrs = sorted(a for a in dis.insns if lo <= a <= hi)
    if not addrs:
        print("no instructions traced in $%04X-$%04X" % (lo, hi))
        return

    prev_end = None
    for addr in addrs:
        if prev_end is not None and addr != prev_end:
            size = addr - prev_end
            print("\n; --- $%04X-$%04X: %d bytes not reached as code ---"
                  % (prev_end, addr - 1, size))
            data = dis.rom.slice(prev_end, min(size, 64))
            for i in range(0, len(data), 16):
                print(";   $%04X  %s" % (prev_end + i,
                                         " ".join("%02X" % b
                                                  for b in data[i:i + 16])))
            if size > 64:
                print(";   ... %d more bytes" % (size - 64))
            print()

        label = dis.labels.get(addr)
        if label:
            callers = dis.callers.get(addr)
            note = ""
            if callers:
                note = "   ; from %s" % ", ".join(
                    "$%04X" % c for c in sorted(callers)[:6])
            print("\n%s:%s" % (label, note))
        print("    " + dis.format(addr))
        prev_end = addr + dis.insns[addr][3]


def cmd_xref(dis, target):
    callers = dis.callers.get(target)
    name = dis.name_for(target) or "$%04X" % target
    if not callers:
        print("nothing traced reaches %s" % name)
        return
    print("%s is reached from %d place(s):" % (name, len(callers)))
    for c in sorted(callers):
        print("  " + dis.format(c))


def parse_addr(s):
    return int(s, 16)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--rom")
    ap.add_argument("--report", action="store_true")
    ap.add_argument("--listing", action="store_true")
    ap.add_argument("--xref", metavar="ADDR")
    ap.add_argument("--from", dest="lo", metavar="ADDR")
    ap.add_argument("--to", dest="hi", metavar="ADDR")
    ap.add_argument("--entry", action="append", metavar="ADDR",
                    help="extra entry point, hex")
    args = ap.parse_args()

    try:
        rom = vicrom.load(args.rom)
    except vicrom.RomError as e:
        print("error: %s" % e, file=sys.stderr)
        return 1

    dis = Disassembly(rom)
    entries = default_entries(rom)
    for extra in (args.entry or []):
        a = parse_addr(extra)
        entries.append((a, "entry_%04X" % a))
    dis.trace(entries)

    if args.xref:
        cmd_xref(dis, parse_addr(args.xref))
    elif args.listing:
        lo = parse_addr(args.lo) if args.lo else vicrom.ROM_BASE
        hi = parse_addr(args.hi) if args.hi else vicrom.ROM_END - 1
        cmd_listing(dis, lo, hi)
    else:
        cmd_report(dis)
    return 0


if __name__ == "__main__":
    sys.exit(main())
