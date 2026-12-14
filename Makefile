# avlib - portable C89 AcuVoice core
CC ?= cc
CFLAGS ?= -O2
# set these for 'make check': directories of the AcuVoice voice bank and dictionaries
SNDBANK ?=
DICT ?=
ALLCFLAGS = -std=c89 -pedantic -Wall -Wno-unused-label -Wno-unused-variable -Wno-tautological-compare -Iinclude -Isrc $(CFLAGS)
B ?= build
CORE = $(patsubst src/%.c,$(B)/%.o,$(wildcard src/avcore_code*.c)) $(B)/avcore_data.o
OBJS = $(CORE) $(B)/avrt.o $(B)/host.o $(B)/avlib.o $(PORTS)
PORTS = $(patsubst src/%.c,$(B)/%.o,$(wildcard src/port_*.c))

all: $(B)/libavlib.a $(B)/avsay

$(B)/%.o: src/%.c src/avrt.h src/avhost.h src/avport.h include/avlib.h
	@mkdir -p $(B)
	$(CC) $(ALLCFLAGS) -c $< -o $@

$(B)/libavlib.a: $(OBJS)
	ar rcs $@ $(OBJS)

$(B)/avsay: tools/avsay.c $(B)/libavlib.a
	$(CC) $(ALLCFLAGS) tools/avsay.c $(B)/libavlib.a -lm -o $@

check: $(B)/avsay
	@test -n "$(SNDBANK)" -a -n "$(DICT)" || { echo 'usage: make check SNDBANK=.../Ulaw08Sb/ DICT=.../Dictfls/'; exit 2; }
	AVSAY=$(CURDIR)/$(B)/avsay sh tests/check.sh $(SNDBANK) $(DICT) 4

# regenerate src/avcore_* from avcore.dll (needs python3 and GNU objdump)
regen:
	@test -n "$(AVCORE_DLL)" || { echo 'usage: make regen AVCORE_DLL=path/to/avcore.dll'; exit 2; }
	mkdir -p build-regen && cd build-regen && AVCORE_DLL=$(abspath $(AVCORE_DLL)) AVWORK=. python3 ../translator/cfg.py > cfg.log && AVCORE_DLL=$(abspath $(AVCORE_DLL)) AVWORK=. python3 ../translator/gen.py ../src

clean:
	rm -rf build build-*
.PHONY: all check regen clean
