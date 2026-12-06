# DxMap for Atari - build with the m68k-atari-mint cross toolchain
PREFIX  = m68k-atari-mint
CC      = $(PREFIX)-gcc
STRIP   = $(PREFIX)-strip
CFLAGS  = -O2 -Wall -Wextra -Wno-unused-parameter -fomit-frame-pointer
LIBS    = -lwindom -lgem -lldg

all: dxmap.prg dxmap020.prg dxmapcf.prg

# any 68000 machine (ST/STE, TT, Falcon, Hades, Milan, EmuTOS, ...)
dxmap.prg: dxmap.c
	$(CC) $(CFLAGS) -m68000 -o $@ $< $(LIBS)
	$(STRIP) $@

# 68020-68060 (TT, Falcon, Hades, Milan)
dxmap020.prg: dxmap.c
	$(CC) $(CFLAGS) -m68020-60 -o $@ $< $(LIBS)
	$(STRIP) $@

# ColdFire V4e (FireBee)
dxmapcf.prg: dxmap.c
	$(CC) $(CFLAGS) -mcpu=5475 -o $@ $< $(LIBS)
	$(STRIP) $@

# Release archives: one ZIP per CPU in dist/, each with a folder DXMAP\ containing the
# program (always named DXMAP.PRG), README.MD (English), LIESMICH.MD (German) and
# LICENSE.TXT (CR/LF line ends for the Atari). Only the fixed paths dist and dist/tmp are ever removed.
VERSION := $(shell sed -n 's/^\#define APPVERSION *"\(.*\)"/\1/p' dxmap.c)

dist: all
	rm -rf dist
	mkdir -p dist
	for v in 68000:dxmap.prg 68020-060:dxmap020.prg coldfire:dxmapcf.prg; do \
		cpu=$${v%%:*}; prg=$${v#*:}; \
		rm -rf dist/tmp && mkdir -p dist/tmp/DXMAP || exit 1; \
		cp $$prg dist/tmp/DXMAP/DXMAP.PRG; \
		sed 's/$$/\r/' README.en.md > dist/tmp/DXMAP/README.MD; \
		sed 's/$$/\r/' README.md    > dist/tmp/DXMAP/LIESMICH.MD; \
		sed 's/$$/\r/' LICENSE   > dist/tmp/DXMAP/LICENSE.TXT; \
		(cd dist/tmp && zip -q -X -r ../dxmap-$(VERSION)-$$cpu.zip DXMAP) || exit 1; \
	done
	rm -rf dist/tmp
	ls -l dist

clean:
	rm -f dxmap.prg dxmap020.prg dxmapcf.prg
	rm -rf dist

.PHONY: all dist clean