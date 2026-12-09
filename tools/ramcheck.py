#!/usr/bin/env python3
"""Check that the hot code is where it is meant to run from.

    python3 tools/ramcheck.py obj/LoopyShamus.elf

The cartridge is slow to fetch from, so the plotter and the dirty composer are
marked SHAMUS_HOT (src/shamus.h) and run from the CPU's on-chip RAM, and
tools/loopy.ld puts libgcc's shift and multiply helpers in work RAM. A routine
that loses its mark, or a linker-script edit that drops the helpers back into
the cartridge, costs frame time on a console and fails nothing else -- LoopyMSE
does not show it and no test notices. So the build reads the linked ELF's
symbol table and stops if:

  * a routine the sources mark SHAMUS_HOT is not in on-chip RAM
    (0x0F000000..0x0F0003EF);
  * a shift or multiply helper that was linked is not in work RAM
    (0x09000000..0x0907FFFF).

Standard library only. (After LoopyAttorney's aa_ramfunc_check.py.)
"""
import glob
import os
import re
import struct
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RAM_LO, RAM_HI = 0x09000000, 0x09080000
ONCHIP_LO, ONCHIP_HI = 0x0F000000, 0x0F0003F0
HELPERS = ('___ashlsi3', '___ashrsi3', '___lshrsi3', '___mulsi3',
           '___ashlsi3_r0', '___ashrsi3_r0', '___lshrsi3_r0',
           '___ashiftrt_r4_0')

HOT = re.compile(r'^SHAMUS_HOT\s+[^;{()]*?\b([A-Za-z_]\w*)\s*\(', re.M)


def symbols(path):
    """-> {name: address} for the ELF's functions (32-bit, either endian)."""
    data = open(path, 'rb').read()
    if data[:4] != b'\x7fELF' or data[4] != 1:
        raise ValueError(f'{path}: not a 32-bit ELF')
    e = '<' if data[5] == 1 else '>'
    shoff, = struct.unpack_from(e + 'I', data, 0x20)
    shentsize, shnum = struct.unpack_from(e + 'HH', data, 0x2E)
    sections = [struct.unpack_from(e + 'IIIIIIIIII', data, shoff + i * shentsize)
                for i in range(shnum)]
    out = {}
    for sh in sections:
        if sh[1] != 2:                  # SHT_SYMTAB
            continue
        strtab = sections[sh[6]]
        for k in range(sh[5] // 16):
            name, value, _size, info, _o, _shndx = struct.unpack_from(
                e + 'IIIBBH', data, sh[4] + 16 * k)
            if info & 0xF != 2:         # STT_FUNC
                continue
            at = strtab[4] + name
            out[data[at:data.index(b'\0', at)].decode('ascii')] = value
    return out


def hot_routines():
    names = {}
    for path in sorted(glob.glob(os.path.join(REPO, 'src', '*.c'))
                       + glob.glob(os.path.join(REPO, 'platform', '*.c'))):
        text = open(path, encoding='utf-8').read()
        for m in HOT.finditer(text):
            names.setdefault(m.group(1), os.path.relpath(path, REPO))
    return names


def main(argv):
    if len(argv) != 1:
        print('usage: ramcheck.py <elf>', file=sys.stderr)
        return 2
    syms = symbols(argv[0])
    problems, on_chip, helpers = [], 0, 0
    for name, path in sorted(hot_routines().items()):
        # The routine itself, or GCC's specialised copies of it
        # (`.constprop.0`, `.isra.0`), which keep its section.
        found = [(s, at) for s, at in syms.items()
                 if s == '_' + name or s.startswith('_' + name + '.')]
        if not found:
            problems.append(f'{name} ({path}) is marked SHAMUS_HOT and is '
                            f'not in the ELF')
        for s, at in found:
            if ONCHIP_LO <= at < ONCHIP_HI:
                on_chip += 1
            else:
                problems.append(f'{name} ({path}) as {s} at {at:#010x}, '
                                f'not in on-chip RAM')
    for h in HELPERS:
        at = syms.get(h)
        if at is None:
            continue
        helpers += 1
        if not RAM_LO <= at < RAM_HI:
            problems.append(f'{h} at {at:#010x}, not in work RAM '
                            f'(tools/loopy.ld)')
    for p in problems:
        print(f'ramcheck: {p}', file=sys.stderr)
    print(f'ramcheck: {on_chip} routines on-chip, {helpers} libgcc helpers '
          f'in work RAM'
          + (f'; {len(problems)} problem(s)' if problems else ''))
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
