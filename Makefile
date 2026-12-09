# Makefile for ANSITAPE
#
# This program creates, reads, writes, and takes directory listings of
# ANSI-formatted tapes.
#
# This program was developed at
#
# HQDA Army Artificial Intelligence Center
# Pentagon Attn: DACS-DMA
# Washington, DC  20310-0200
#
# Phone: (202) 694-6900
#
# THIS PROGRAM IS IN THE PUBLIC DOMAIN.
#
# ---------------------------------------------------------------------
# Modernized build (2026):
#   - sources live in src/, ALL build products go into build/
#   - strict ISO C90 with full warnings
#   - the physical tape (mtio) backend is compiled only where
#     <sys/mtio.h> exists (i.e. not on macOS); the SIMH tape image
#     backend is always compiled
#
# Targets:
#   all       build build/ansitape (default)
#   clean     remove build/
#   install   install the binary and manual pages under PREFIX
#
# Useful variables (override on the command line, e.g. `make PREFIX=/opt`):
#   PREFIX           installation prefix, default /usr/local
#   CCOPT            extra compiler options, e.g. -g
#   EBCDIC=-DEBCDIC  enable IBM EBCDIC tape support (-e/-i options)


CC	= cc

PREFIX	= /usr/local
BINDIR	= $(PREFIX)/bin
MANDIR	= $(PREFIX)/share/man

UNAME	= $(shell uname -s)

# Strict ANSI C90; POSIX symbols (fileno, getlogin, ...) must stay
# visible, which strict mode alone would hide.
CFLAGS	= -std=c89 -pedantic -O2 -g -Wall -Wextra
CFLAGS	+= -D_POSIX_C_SOURCE=200809L
CFLAGS	+= $(CCOPT) $(EBCDIC)

# Physical tape devices are supported only where the mtio interface
# exists.  macOS no longer supports tape drives; there we build the
# SIMH image backend only.
ifneq ($(UNAME),Darwin)
CFLAGS	+= -DHAVE_MTIO
endif


BUILD	= build
BIN	= $(BUILD)/ansitape
OBJS	= $(BUILD)/ansitape.o $(BUILD)/tables.o $(BUILD)/tapedio.o
TXT	= $(BUILD)/ansitape.1.txt $(BUILD)/ansitape.5.txt


all: $(BIN) $(TXT)

docs: $(TXT)

$(BUILD):
	mkdir -p $(BUILD)

$(BIN): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS)

$(BUILD)/ansitape.o: src/ansitape.c src/ansitape.h src/tapedio.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ src/ansitape.c

$(BUILD)/tapedio.o: src/tapedio.c src/tapedio.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ src/tapedio.c

$(BUILD)/tables.o: src/tables.c | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ src/tables.c

# Formatted plain-text manual pages.  If the roff toolchain is missing
# or fails, fall back to copying the roff source: documentation must
# never break the build.  The output is staged in a .tmp file so a
# failed formatting pass cannot leave an empty .txt behind.
$(BUILD)/ansitape.1.txt: src/ansitape.1 | $(BUILD)
	@if command -v nroff >/dev/null 2>&1 && command -v col >/dev/null 2>&1 \
	   && GROFF_NO_SGR=1 nroff -Tascii -man $< | col -b > $@.tmp \
	   && test -s $@.tmp; \
	then mv $@.tmp $@; \
	else cp $< $@; \
	echo "warning: could not format $< - copied roff source for $@"; \
	fi

$(BUILD)/ansitape.5.txt: src/ansitape.5.tbl | $(BUILD)
	@if command -v tbl >/dev/null 2>&1 && command -v nroff >/dev/null 2>&1 \
	   && command -v col >/dev/null 2>&1 \
	   && GROFF_NO_SGR=1 tbl $< | nroff -Tascii -man | col -b > $@.tmp \
	   && test -s $@.tmp; \
	then mv $@.tmp $@; \
	else cp $< $@; \
	echo "warning: could not format $< - copied roff source for $@"; \
	fi

clean:
	rm -rf $(BUILD)

TESTFLAGS	= -fsanitize=address,undefined -fno-omit-frame-pointer

# Phase 0 regression infrastructure.  Python 3 is a test-only dependency.
test: $(BIN)
	python3 tests/run_tests.py $(BIN)

test-sanitize:
	$(MAKE) --no-print-directory BUILD=build/asan \
		CFLAGS="$(CFLAGS) $(TESTFLAGS)" build/asan/ansitape
	python3 tests/run_tests.py build/asan/ansitape

test-ebcdic:
	$(MAKE) --no-print-directory BUILD=build/ebcdic EBCDIC=-DEBCDIC \
		build/ebcdic/ansitape
	python3 tests/run_tests.py build/ebcdic/ansitape

# Mocked physical-tape backend tests: the mtio code path is compiled
# against a minimal shim header; ioctls stay real and fail on non-tape
# media, which is what the device error-path tests assert.
test-mtio:
	$(MAKE) --no-print-directory BUILD=build/mtio \
		CFLAGS="$(CFLAGS) -DHAVE_MTIO -Itests/mtio_shim" \
		build/mtio/ansitape
	python3 tests/run_tests.py build/mtio/ansitape

install: $(BIN)
	mkdir -p $(BINDIR)
	cp $(BIN) $(BINDIR)/ansitape
	mkdir -p $(MANDIR)/man1 $(MANDIR)/man5
	cp src/ansitape.1 $(MANDIR)/man1/ansitape.1
	if tbl src/ansitape.5.tbl > $(MANDIR)/man5/ansitape.5 2>/dev/null; \
	then :; \
	else cp src/ansitape.5.tbl $(MANDIR)/man5/ansitape.5; \
	fi

.PHONY: all clean install docs test test-sanitize test-ebcdic test-mtio
