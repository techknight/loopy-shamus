# Shamus for the Casio Loopy
#
# A native reimplementation of the VIC-20 cartridge release of Shamus
# (Synapse Software / HES, 1983, Tom Griner) for the Casio Loopy.
#
# Produces:
#   LoopyShamus.bin             - native big-endian (LoopyMSE, Floopy Drive)
#   LoopyShamus-byteswapped.bin - byteswapped (mask-ROM / some flashers)
#
# Layout follows the loopy-homebrew-template by way of loopy-sopwith and
# loopy-maniac: boot/ is the SH-1 startup and vector table, platform/ is the
# Casio Loopy backend, and src/ is the game core -- which is kept free of any
# hardware dependency so host/ can build the same sources natively for
# debugging and regression testing. See Makefile.host.

# Cart battery-backed save RAM (high scores).
SRAMSIZE  = 8K
# The game core is iterative, not recursive; the template default is 2K and
# 8K is comfortable headroom.
STACKSIZE = 8K
ROMSIZE   = 4M

# SuperH cross-compiler, from the Wonderful Toolchain. Override if installed
# elsewhere -- on this machine it lives in the home directory, because root was
# not available when it was set up:
#
#   make WONDERFUL_TOOLCHAIN=$HOME/wonderful
#
# Also required: python3 (ROM checksum fixer) and dd (byteswapped image).
WONDERFUL_TOOLCHAIN ?= /opt/wonderful
TOOLBIN ?= $(WONDERFUL_TOOLCHAIN)/toolchain/gcc-sh-elf/bin/
PREFIX  ?= sh-elf-
CC  = $(TOOLBIN)$(PREFIX)gcc
OBJ = $(TOOLBIN)$(PREFIX)objcopy

FIXROM = /usr/bin/env python3 ./tools/fixrom.py

OBJDIR = ./obj
ROM    = ./LoopyShamus.bin
ROMSWP = ./LoopyShamus-byteswapped.bin
# Kept alongside the ROMs; carries the DWARF info for debugging.
ELF    = ./LoopyShamus.elf

LDSCRIPT = ./tools/loopy.ld

SRCS_S = $(wildcard boot/*.s)
# ---- loopy-soundlib -------------------------------------------------------
# Vendored, pinned, GPL-3.0-or-later. See third_party/loopy-soundlib/VENDORED.md
# -- which also carries an outreach obligation that applies before any public
# release of this port.
LPSDIR   = third_party/loopy-soundlib
SRCS_LPS = $(wildcard $(LPSDIR)/lps/*.c)
INC_LPS  = -I$(LPSDIR)/lps
# ---------------------------------------------------------------------------

SRCS_C = $(wildcard boot/*.c) $(wildcard platform/*.c) $(wildcard src/*.c)          $(SRCS_LPS)

OBJS = $(patsubst %.s,$(OBJDIR)/%.o,$(SRCS_S)) \
       $(patsubst %.c,$(OBJDIR)/%.o,$(SRCS_C))

OPTIMIZE = -O2

INCLUDES = -Iinclude -Iplatform -Isrc $(INC_LPS)

CFLAGS  = $(OPTIMIZE) -g -gdwarf-4
# -m1 selects the SH-1 ISA. -mrenesas is not optional: without it,
# __attribute__((interrupt_handler)) generates the wrong prologue, and the
# calling convention stops matching the BIOS.
CFLAGS += -m1 -mrenesas
# Emit header dependencies alongside each object, so editing a header actually
# rebuilds what depends on it.
CFLAGS += -MMD -MP
CFLAGS += -ffreestanding
CFLAGS += -falign-functions=4 -ffunction-sections -fdata-sections
CFLAGS += -fomit-frame-pointer -fno-asynchronous-unwind-tables -fno-unwind-tables
CFLAGS += $(INCLUDES)
CFLAGS += -DCASIO_LOOPY

# Boot checkpoint trace via a scratch VDP register; see lp_platform.h. The
# serial port is not a reliable early-boot channel, but BM_COL_LATCH[0] is
# logged on write by LoopyMSE and survives a hard hang.
#
# Note: make compares file timestamps, not CFLAGS, so toggling this on its own
# rebuilds nothing. Run `make clean` when you change it.
# Compile a replay script into the cartridge and drive the game from it,
# bypassing the pad. LoopyMSE's synthesised input lands on a minority of
# frames, which makes any question about behaviour over time unanswerable from
# outside. See platform/lp_autopilot.c. Implies TRACE.
#
# Same timestamp caveat as TRACE: run `make clean` when you change it.
AUTOPILOT ?= 0
ifeq ($(AUTOPILOT),1)
CFLAGS += -DLP_AUTOPILOT -DLP_TRACE_BOOT
endif

TRACE ?= 0
ifeq ($(TRACE),1)
CFLAGS += -DLP_TRACE_BOOT
endif

# On-screen/serial frame-time breakdown; see platform/lp_main.c. Same
# timestamp caveat as TRACE: run `make clean` when you change it.
PROFILE ?= 0
ifeq ($(PROFILE),1)
CFLAGS += -DLP_PROFILE -DLP_TRACE_BOOT
endif

# Map the shoulder buttons to the room tour (L back, R forward, through both
# levels and the Lair). A debug affordance, off by default: the shoulders are
# easy to graze on a real pad, and a graze mid-walk looks exactly like a
# broken room transition. The core always understands SHAMUS_IN_NEXT/PREV --
# this only decides whether the pad can produce them. Same timestamp caveat
# as TRACE: run `make clean` when you change it.
CHEAT ?= 0
ifeq ($(CHEAT),1)
CFLAGS += -DLP_CHEAT
endif

SIZEDEFS  = -Wl,--defsym=SRAMSIZE=$(SRAMSIZE)
SIZEDEFS += -Wl,--defsym=STACKSIZE=$(STACKSIZE)

LDFLAGS  = -nostartfiles -Wl,--gc-sections -Wl,--no-warn-rwx-segment
# A stray section silently vanishing is a very expensive bug on a machine with
# no MMU; make it a link error instead.
LDFLAGS += -Wl,--orphan-handling=error -Wl,--print-memory-usage
LDFLAGS += $(SIZEDEFS) -Wl,-T $(LDSCRIPT)

# picolibc supplies string/memory routines and malloc. It must come after the
# objects; the stdio FILE layer is never referenced (see lp_sys.c).
LIBS = -lc

# Note: the printf family comes from platform/lp_printf.c, not picolibc --
# this toolchain's default picolibc printf silently drops %s and field widths.

# Assets extracted from the cartridge at build time. The cartridge is not in
# this repository and never may be, so these headers are generated, never
# committed -- the tools verify the image by hash before reading it.
#
# Generation has to run where vic20/ is reachable. scripts/build.sh therefore
# runs `make gen` in the source tree before copying anything to a WSL-native
# build directory.
GEN_HEADERS = src/shamus_gfx.h src/shamus_text.h src/shamus_music.h src/shamus_rooms.h src/shamus_font.h

.PHONY: all clean rom dump gen

all: rom

gen: $(GEN_HEADERS)

src/shamus_gfx.h: tools/extract_gfx.py tools/vicrom.py
	python3 tools/extract_gfx.py --c > $@

src/shamus_text.h: tools/extract_text.py tools/vicrom.py
	python3 tools/extract_text.py --c > $@

src/shamus_music.h: tools/extract_music.py tools/vicrom.py
	python3 tools/extract_music.py --c > $@

src/shamus_rooms.h: tools/extract_rooms.py tools/vicrom.py
	python3 tools/extract_rooms.py --c > $@

src/shamus_font.h: tools/vicchar.py
	python3 tools/vicchar.py --c > $@

rom: $(ROM) $(ROMSWP)

$(ELF): $(OBJS)
	$(CC) $(LDFLAGS) $^ $(LIBS) -o $@

$(ROM): $(ELF)
	$(OBJ) -O binary $< $@
	$(FIXROM) $@

# Byteswapped variant for tooling that expects 16-bit word-swapped images.
$(ROMSWP): $(ROM)
	dd if=$< of=$@ conv=swab status=none

$(OBJDIR)/%.o: %.s
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(OBJDIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

dump:
	@echo "size: $$(stat -c%s $(ROM)) bytes"
	@od -Ax -tx1 $(ROM) | head -2

clean:
	rm -rf $(OBJDIR) $(ELF) $(ROM) $(ROMSWP)

# Pull in the generated header dependencies. Must come last, and the dash
# suppresses the "no such file" noise on a clean tree.
-include $(OBJS:.o=.d)
