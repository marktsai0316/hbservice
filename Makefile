# Linux：make
# Windows（MinGW-w64）：gmake CROSS=
CROSS   ?= x86_64-w64-mingw32-
CC      := $(CROSS)gcc
CFLAGS  ?= -O2
CFLAGS  += -std=gnu11 -Wall -Wextra -municode
LDFLAGS += -municode -static -s
LDLIBS  := -ladvapi32 -lshell32 -luserenv -lwtsapi32 -lwinmm -lpdh -ldxgi -ldxguid -lm

SRC := $(wildcard src/*.c)
OBJ := $(SRC:src/%.c=build/%.o)
EXE := build/hbservice.exe

all: $(EXE) build/hbservice.ini

$(EXE): $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

build/%.o: src/%.c src/common.h | build
	$(CC) $(CFLAGS) -c -o $@ $<

build/hbservice.ini: hbservice.ini | build
	cp $< $@

build:
	mkdir -p build

clean:
	rm -rf build

.PHONY: all clean
