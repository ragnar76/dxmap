# DxMap for Atari - build with the m68k-atari-mint cross toolchain
#
#   make        three programs in build/: dxmap.prg (68000), dxmap020.prg (68020-060),
#               dxmapcf.prg (ColdFire); objects per CPU in build/68000, build/020, build/cf
#   make dist   release archives in dist/
#   make clean  removes objects, programs and dist/ (other files in build/ stay)
PREFIX  = m68k-atari-mint
CC      = $(PREFIX)-gcc
STRIP   = $(PREFIX)-strip
CFLAGS  = -O2 -Wall -Wextra -Wno-unused-parameter -fomit-frame-pointer
LIBS    = -lwindom -lgem -lldg

SRC     := $(wildcard src/*.c)
HDR     := src/dxmap.h
B       := build

OBJ_68000 := $(patsubst src/%.c,$(B)/68000/%.o,$(SRC))
OBJ_020   := $(patsubst src/%.c,$(B)/020/%.o,$(SRC))
OBJ_CF    := $(patsubst src/%.c,$(B)/cf/%.o,$(SRC))

all: $(B)/dxmap.prg $(B)/dxmap020.prg $(B)/dxmapcf.prg

$(B)/68000 $(B)/020 $(B)/cf:
	mkdir -p $@

# any 68000 machine (ST/STE, TT, Falcon, Hades, Milan, EmuTOS, ...)
$(B)/68000/%.o: src/%.c $(HDR) | $(B)/68000
	$(CC) $(CFLAGS) -m68000 -c -o $@ $<
$(B)/dxmap.prg: $(OBJ_68000)
	$(CC) -m68000 -o $@ $^ $(LIBS)
	$(STRIP) $@

# 68020-68060 (TT, Falcon, Hades, Milan)
$(B)/020/%.o: src/%.c $(HDR) | $(B)/020
	$(CC) $(CFLAGS) -m68020-60 -c -o $@ $<
$(B)/dxmap020.prg: $(OBJ_020)
	$(CC) -m68020-60 -o $@ $^ $(LIBS)
	$(STRIP) $@

# ColdFire V4e (FireBee)
$(B)/cf/%.o: src/%.c $(HDR) | $(B)/cf
	$(CC) $(CFLAGS) -mcpu=5475 -c -o $@ $<
$(B)/dxmapcf.prg: $(OBJ_CF)
	$(CC) -mcpu=5475 -o $@ $^ $(LIBS)
	$(STRIP) $@

# Release archives: one ZIP per CPU in dist/, each with a folder DXMAP\ containing the
# program (always named DXMAP.PRG), README.MD (English), LIESMICH.MD (German) and
# LICENSE.TXT (CR/LF line ends for the Atari). Only the fixed paths dist and dist/tmp are ever removed.
VERSION := $(shell sed -n 's/^\#define APPVERSION *"\(.*\)"/\1/p' $(HDR))

dist: all
	rm -rf dist
	mkdir -p dist
	for v in 68000:dxmap.prg 68020-060:dxmap020.prg coldfire:dxmapcf.prg; do \
		cpu=$${v%%:*}; prg=$${v#*:}; \
		rm -rf dist/tmp && mkdir -p dist/tmp/DXMAP || exit 1; \
		cp $(B)/$$prg dist/tmp/DXMAP/DXMAP.PRG; \
		sed 's/$$/\r/' docs/README.en.md > dist/tmp/DXMAP/README.MD; \
		sed 's/$$/\r/' README.md         > dist/tmp/DXMAP/LIESMICH.MD; \
		sed 's/$$/\r/' LICENSE           > dist/tmp/DXMAP/LICENSE.TXT; \
		(cd dist/tmp && zip -q -X -r ../dxmap-$(VERSION)-$$cpu.zip DXMAP) || exit 1; \
	done
	rm -rf dist/tmp
	ls -l dist

clean:
	rm -rf $(B)/68000 $(B)/020 $(B)/cf dist
	rm -f $(B)/dxmap.prg $(B)/dxmap020.prg $(B)/dxmapcf.prg

.PHONY: all dist clean
