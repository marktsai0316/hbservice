# Linux：make
# Windows（MinGW-w64）：gmake CROSS=
# 輸出到其他資料夾：make BUILD=<資料夾>
CROSS   ?= x86_64-w64-mingw32-
BUILD   ?= build
CC      := $(CROSS)gcc
WINDRES := $(CROSS)windres
CFLAGS  ?= -O2
CFLAGS  += -std=gnu11 -Wall -Wextra -municode -I$(BUILD)
LDFLAGS += -municode -static -s
LDLIBS  := -ladvapi32 -lshell32 -luserenv -lwtsapi32 -lwevtapi -lgdi32 -lwinmm -lpdh -ldxgi -ldxguid -lm

VERSION := $(shell tr -d '\r\n' < VERSION)
ifeq ($(shell echo '$(VERSION)' | grep -E '^[0-9]+\.[0-9]+\.[0-9]+$$'),)
$(error VERSION must be x.y.z)
endif

SRC  := $(wildcard src/*.c)
OBJ  := $(SRC:src/%.c=$(BUILD)/%.o) $(BUILD)/version.res.o
EXE  := $(BUILD)/hbservice.exe
MAP  := $(BUILD)/hbservice.map
SBOM := $(BUILD)/hbservice.cdx.json
STAGE1 := $(BUILD)/stage1.exe
EMBED  := $(BUILD)/sbom-embed.json $(BUILD)/sbom-list.txt

# 內嵌與外部的 SBOM 使用同一個時間
SOURCE_DATE_EPOCH ?= $(shell date +%s)
export SOURCE_DATE_EPOCH := $(SOURCE_DATE_EPOCH)
SBOM_SH = sh tools/sbom.sh

all: $(EXE) $(SBOM) $(BUILD)/hbservice.ini

# 要先連結才知道用到哪些元件：先連結一次產生 SBOM，再把 SBOM 內嵌後連結成正式的 exe
$(STAGE1): $(OBJ)
	$(CC) $(LDFLAGS) -Wl,-Map=$(MAP) -o $@ $^ $(LDLIBS)

$(BUILD)/sbom-embed.json: $(STAGE1) tools/sbom.sh
	$(SBOM_SH) $(STAGE1) $(MAP) '$(VERSION)' '$(CROSS)' embed > $@.tmp
	mv $@.tmp $@

$(BUILD)/sbom-list.txt: $(STAGE1) tools/sbom.sh
	$(SBOM_SH) $(STAGE1) $(MAP) '$(VERSION)' '$(CROSS)' list > $@.tmp
	mv $@.tmp $@

$(BUILD)/sbom.res.o: src/sbom.rc $(EMBED)
	$(WINDRES) -I$(BUILD) -o $@ $<

$(EXE): $(OBJ) $(BUILD)/sbom.res.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/%.o: src/%.c src/common.h $(BUILD)/version.h
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/version.res.o: src/version.rc $(BUILD)/version.h
	$(WINDRES) -I$(BUILD) -o $@ $<

$(BUILD)/version.h: VERSION | $(BUILD)
	printf '#define HB_VERSION "%s"\n#define HB_VERSION_RC %s,0\n' '$(VERSION)' "$$(echo '$(VERSION)' | tr . ,)" > $@

# SBOM 含有 exe 的雜湊值，exe 一變就要重新產生
$(SBOM): $(EXE) tools/sbom.sh
	$(SBOM_SH) $(EXE) $(MAP) '$(VERSION)' '$(CROSS)' full > $@.tmp
	mv $@.tmp $@

# 已經存在就不覆蓋，裡面可能有使用者的設定
$(BUILD)/hbservice.ini: | $(BUILD)
	cp hbservice.ini $@

$(BUILD):
	mkdir -p $@

# 只刪除編譯產物，保留 hbservice.ini（可能有使用者的設定）
clean:
	rm -f $(OBJ) $(EXE) $(STAGE1) $(MAP) $(SBOM) $(EMBED) $(BUILD)/sbom.res.o $(BUILD)/version.h

.PHONY: all clean
