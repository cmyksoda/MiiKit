# ffl/ on a PC: the checks, and fflrender. On the Wii or Wii U, add
# ffl_char.c, ffl_res.c, ffl_model.c and ffl_soft.c to your own build and
# link zlib (-lz); they need nothing else. Busts (ffl_bust.c) also need
# MiiKit's mii.c, miidraw.c and miibody.c, with MII_NO_OGC off the Wii.

CC      ?= cc
CFLAGS  ?= -std=c99 -O2 -Wall -Wextra
SRC      = ffl_char.c ffl_res.c ffl_model.c ffl_soft.c
BODY     = ffl_bust.c ../mii.c ../miidraw.c ../miibody.c

all: fflrender ffltest

fflrender: tools/fflrender.c $(SRC) $(BODY) miiffl.h fflbust.h ffl_internal.h
	$(CC) $(CFLAGS) -DMII_NO_OGC -I. -I.. tools/fflrender.c $(SRC) $(BODY) -lz -lm -o $@

ffltest: test/ffltest.c $(SRC) ../mii.c miiffl.h ffl_internal.h
	$(CC) $(CFLAGS) -DMII_NO_OGC -I. -I.. test/ffltest.c $(SRC) ../mii.c -lz -lm -o $@

test: ffltest
	./ffltest

clean:
	rm -f fflrender ffltest ffltest-render.raw ffltest-res.dat

.PHONY: all test clean
