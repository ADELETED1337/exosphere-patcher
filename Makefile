DEVKITPRO ?= /opt/devkitpro
DEVKITA64  = $(DEVKITPRO)/devkitA64
PREFIX     = $(DEVKITA64)/bin/aarch64-none-elf-
CXX        = $(PREFIX)g++
ELF2NRO    = $(DEVKITPRO)/tools/bin/elf2nro
NACPTOOL   = $(DEVKITPRO)/tools/bin/nacptool

APP_TITLE   := Exosphere Patcher
APP_AUTHOR  := ADELETED1337
APP_VERSION := 1.0.0

ICON_FILE   := $(if $(wildcard icon.jpg),icon.jpg,$(DEVKITPRO)/libnx/default_icon.jpg)

CXXFLAGS := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE -O2 -std=gnu++20 \
            -Wall -Wextra -Werror -ffunction-sections -fdata-sections -D__SWITCH__ \
            -isystem $(DEVKITPRO)/libnx/include -isystem $(DEVKITPRO)/portlibs/switch/include -Isource

LDFLAGS  := -specs=$(DEVKITPRO)/libnx/switch.specs -g -march=armv8-a+crc+crypto -mtune=cortex-a57 \
            -mtp=soft -fPIE -Wl,-Map,build/exosphere_patcher.map \
            -L$(DEVKITPRO)/portlibs/switch/lib -L$(DEVKITPRO)/libnx/lib -llz4 -lnx

all: out/exosphere_patcher.nro

build/exosphere_patcher.nacp:
	@mkdir -p build out
	$(NACPTOOL) --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@

build/exosphere_patcher.elf: source/main.cpp source/patcher_core.hpp
	@mkdir -p build out
	$(CXX) $(CXXFLAGS) source/main.cpp $(LDFLAGS) -o $@

out/exosphere_patcher.nro: build/exosphere_patcher.elf build/exosphere_patcher.nacp
	$(ELF2NRO) build/exosphere_patcher.elf $@ --nacp=build/exosphere_patcher.nacp --icon="$(ICON_FILE)"

clean:
	rm -rf build out

.PHONY: all clean
