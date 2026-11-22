# Shamus for the Casio Loopy
#
# A native reimplementation of the VIC-20 cartridge release of Shamus
# (Synapse Software / HES, 1983, Tom Griner) for the Casio Loopy.
#
# Produces:
#   LoopyShamus.bin               - native big-endian (LoopyMSE, Floopy Drive)
#   LoopyShamus-little-endian.bin - little-endian 16-bit words (MAME)
#   obj/LoopyShamus.elf           - the same with its debug info
#
# scripts/build.sh with no arguments also files the two ROMs under release/
# by the No-Intro convention.
#
# Layout follows the loopy-homebrew-template:
# boot/ is the SH-1 startup and vector table, platform/ is the
# Casio Loopy backend, and src/ is the game core -- which is kept free of any
# hardware dependency so host/ can build the same sources natively for
# debugging and regression testing. See Makefile.host.

# Cart battery-backed save RAM: the high score in its last 16 bytes, and in
# PROFILE=1 builds the profile log below it (platform/lp_save.h; 8K assumed).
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
# Also required: python3 (ROM checksum fixer) and dd (little-endian image).
WONDERFUL_TOOLCHAIN ?= /opt/wonderful
TOOLBIN ?= $(WONDERFUL_TOOLCHAIN)/toolchain/gcc-sh-elf/bin/
PREFIX  ?= sh-elf-
CC  = $(TOOLBIN)$(PREFIX)gcc
OBJ = $(TOOLBIN)$(PREFIX)objcopy

FIXROM = /usr/bin/env python3 ./tools/fixrom.py

OBJDIR = ./obj
ROM    = ./LoopyShamus.bin
ROMSWP = ./LoopyShamus-little-endian.bin
# Carries the DWARF info for debugging; kept in obj/, out of players' way.
ELF    = $(OBJDIR)/LoopyShamus.elf

LDSCRIPT = ./tools/loopy.ld

SRCS_S = $(wildcard boot/*.s)
# The sound driver (platform/lps/) is part of this project.
SRCS_C = $(wildcard boot/*.c) $(wildcard platform/*.c) $(wildcard src/*.c) \
         $(wildcard platform/lps/*.c)

OBJS = $(patsubst %.s,$(OBJDIR)/%.o,$(SRCS_S)) \
       $(patsubst %.c,$(OBJDIR)/%.o,$(SRCS_C))

OPTIMIZE = -O2

INCLUDES = -Iinclude -Iplatform -Iplatform/lps -Isrc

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
# Changing any of the switches below rebuilds everything: see obj/.flags.

# Compile a replay script into the cartridge and drive the game from it,
# bypassing the pad. LoopyMSE's synthesised input lands on a minority of
# frames, which makes any question about behaviour over time unanswerable from
# outside. See platform/lp_autopilot.c. Implies TRACE.
AUTOPILOT ?= 0
ifeq ($(AUTOPILOT),1)
CFLAGS += -DLP_AUTOPILOT -DLP_TRACE_BOOT
endif

TRACE ?= 0
ifeq ($(TRACE),1)
CFLAGS += -DLP_TRACE_BOOT
endif

# Frame-time breakdown of the shipping loop, drawn in the left border where a
# console shows it and repeated on the trace register for LoopyMSE's log; see
# platform/lp_profile.c for what each line means. Every window of it is also
# logged into the cartridge's SRAM (platform/lp_proflog.c), which the game
# does not otherwise use: dump it and read it with tools/proflog.py.
#
# PROFFINE=1 times with the timer's own counter (half-microsecond steps) where
# PROFILE alone has the 2 ms tick. Console builds only: LoopyMSE asserts on
# the 16-bit read of TCNT it takes. Implies PROFILE.
PROFILE ?= 0
PROFFINE ?= 0
ifeq ($(PROFFINE),1)
override PROFILE = 1
CFLAGS += -DLP_PROFILE_FINE
endif
ifeq ($(PROFILE),1)
CFLAGS += -DLP_PROFILE -DLP_TRACE_BOOT
endif

# Map the shoulder buttons to the room tour (L back, R forward, through both
# levels and the Lair). A debug affordance, off by default: the shoulders are
# easy to graze on a real pad, and a graze mid-walk looks exactly like a
# broken room transition. The core always understands SHAMUS_IN_NEXT/PREV --
# this only decides whether the pad can produce them.
CHEAT ?= 0
ifeq ($(CHEAT),1)
CFLAGS += -DLP_CHEAT
endif

# The Sticker Shock splash before the title (platform/lp_splash.c). SPLASH=0
# leaves it out, for a test ROM that should get to the game at once.
SPLASH ?= 1
ifeq ($(SPLASH),0)
CFLAGS += -DLP_NO_SPLASH
endif

# The whole game played by itself, for filming on a console: level one,
# level two and the Shadow's Lair, from a script the host solver wrote
# (src/fullrun_script.h, make -f Makefile.host fullrun), then the title and
# round again. See platform/lp_fullrun.c. Not with AUTOPILOT.
FULLRUN ?= 0
ifeq ($(FULLRUN),1)
ifeq ($(AUTOPILOT),1)
$(error FULLRUN=1 and AUTOPILOT=1 both drive the game; pick one)
endif
CFLAGS += -DLP_FULLRUN
endif

# The cartridge runs at one wait state instead of the BIOS's two
# (platform/lp_cartwait.c, from loopy-umihara, whose test passed on two
# Floopy Drives from different batches). CARTWAIT=2 keeps the BIOS's
# setting, for a cartridge that cannot keep up.
CARTWAIT ?= 1
ifeq ($(CARTWAIT),2)
CFLAGS += -DLP_CARTWAIT_BIOS
endif

# Extra flags from the command line, for a diagnostic build.
CFLAGS += $(CFLAGS_EXTRA)

# make compares timestamps, not flags, so a switch changed on its own would
# rebuild nothing -- and scripts/build.sh keeps obj/ between runs, so a
# CHEAT=1 or AUTOPILOT=1 object would quietly survive into the next ordinary
# ROM. The set of switches is stamped into a sentinel every object depends
# on; its timestamp moves only when the set changes. (Pattern from LoopyDOOM.)
.DEFAULT_GOAL := all
FLAGSIG := SRAMSIZE=$(SRAMSIZE) STACKSIZE=$(STACKSIZE) OPTIMIZE=$(OPTIMIZE) AUTOPILOT=$(AUTOPILOT) TRACE=$(TRACE) PROFILE=$(PROFILE) PROFFINE=$(PROFFINE) CHEAT=$(CHEAT) SPLASH=$(SPLASH) CARTWAIT=$(CARTWAIT) FULLRUN=$(FULLRUN) EXTRA=$(CFLAGS_EXTRA)
.PHONY: force
force:
$(OBJDIR)/.flags: force
	@mkdir -p $(OBJDIR)
	@printf '%s\n' '$(FLAGSIG)' | cmp -s - $@ 2>/dev/null || printf '%s\n' '$(FLAGSIG)' > $@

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

# The version the splash shows: the newest v* tag in the git history, by
# tools/version.py, which rewrites the header only when the text changes.
# `make gen` refreshes it every time, in the source tree where .git is; the
# file rule is for a build that starts without one.
GEN_VERSION = src/shamus_version.h
GEN_HEADERS += $(GEN_VERSION)

.PHONY: all clean rom dump gen version

version:
	python3 tools/version.py $(GEN_VERSION)

$(GEN_VERSION):
	python3 tools/version.py $@

# An extractor that throws has already truncated the header it was writing;
# without this make keeps the stump, calls it up to date, and the build goes
# on to fail somewhere less obvious (or the tests run a stale binary).
.DELETE_ON_ERROR:

all: rom

gen: version $(GEN_HEADERS)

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

# The headers must exist before anything that includes them is compiled.
$(OBJS): $(GEN_HEADERS)

# The linker scripts decide where the hot code runs from, so an edit to one
# has to relink; so do the sizes, which only the link sees.
$(ELF): $(OBJS) $(wildcard tools/*.ld) $(OBJDIR)/.flags
	$(CC) $(LDFLAGS) $(OBJS) $(LIBS) -o $@
	python3 tools/ramcheck.py $@

$(ROM): $(ELF)
	$(OBJ) -O binary $< $@
	$(FIXROM) $@

# The little-endian image MAME takes: each 16-bit word's two bytes
# swapped (the cartridge bus is 16 bits wide).
$(ROMSWP): $(ROM)
	dd if=$< of=$@ conv=swab status=none

$(OBJDIR)/%.o: %.s $(OBJDIR)/.flags
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(OBJDIR)/%.o: %.c $(OBJDIR)/.flags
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
