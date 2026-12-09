#-------------------------------------------------------------------------------
# CozyDock — Desk Clock, Pomodoro Companion & Lo-Fi Player for Nintendo 3DS
# Author: MikePinku (pinkythegawd)
# Targets: .3dsx (Homebrew Launcher) and .cia (Home Menu, via makerom)
#
# Dependencies (install with dkp-pacman):
#   3ds-mpg123 3ds-curl 3ds-mbedtls 3ds-jansson 3ds-libctru 3ds-citro2d 3ds-citro3d
#-------------------------------------------------------------------------------
ifeq ($(strip $(DEVKITARM)),)
$(error "Please set DEVKITARM in your environment. export DEVKITARM=<path to>/devkitARM")
endif

export DEVKITPRO ?= $(patsubst %/,%,$(dir $(DEVKITARM)))

# Self-contained build: define the library roots ourselves.
PORTLIBS := $(DEVKITPRO)/portlibs/3ds
CTRULIB  := $(DEVKITPRO)/libctru

#-------------------------------------------------------------------------------
# Build metadata
#-------------------------------------------------------------------------------
TARGET           := CozyDock
BUILD            := build
SOURCES          := source
INCLUDES         := include
DATA             := data

APP_TITLE        := CozyDock
APP_AUTHOR       := MikePinku
APP_DESCRIPTION  := Desk clock, Pomodoro companion & Lo-Fi player
APP_ICON         := meta/icon.png
APP_PRODUCT_CODE := CTR-P-CDCK
APP_UNIQUE_ID    := 0x3A6D1
APP_VERSION      := 1.0.0

#-------------------------------------------------------------------------------
# Toolchain binaries
#-------------------------------------------------------------------------------
PREFIX     := $(DEVKITARM)/bin/arm-none-eabi-
CC         := $(PREFIX)gcc
CXX        := $(PREFIX)g++
AR         := $(PREFIX)gcc-ar
OBJCOPY    := $(PREFIX)objcopy
SMDHTOOL   ?= $(DEVKITPRO)/tools/bin/smdhtool
_3DSXTOOL  ?= $(DEVKITPRO)/tools/bin/3dsxtool
MAKEROM    ?= $(DEVKITPRO)/tools/bin/makerom
BANNERTOOL ?= $(DEVKITPRO)/tools/bin/bannertool

#-------------------------------------------------------------------------------
# Libraries & paths
#-------------------------------------------------------------------------------
LIBS    := -lcitro2d -lcitro3d -lmpg123 -lcurl -lmbedtls -lmbedx509 \
           -lmbedcrypto -ljansson -lz -lctru -lm
LIBDIRS := $(PORTLIBS) $(CTRULIB)
INCLUDE := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
           $(foreach dir,$(LIBDIRS),-I$(dir)/include) \
           -I$(CURDIR)/$(BUILD)
LIBPATHS := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)

#-------------------------------------------------------------------------------
# Flags (Old 3DS friendly: armv6k, C++17; libctru ships hard-float ABI libs)
#-------------------------------------------------------------------------------
ARCH     := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CFLAGS   := -g -Wall -Wextra -O2 -mword-relocations -ffunction-sections \
            -fdata-sections $(ARCH) -D_GNU_SOURCE
CXXFLAGS := $(CFLAGS) -std=gnu++17 -fno-rtti -fno-exceptions
ASFLAGS  := -g $(ARCH)
LDFLAGS  := -specs=3dsx.specs -g $(ARCH) -Wl,--gc-sections \
            -Wl,-Map,$(TARGET).map

#-------------------------------------------------------------------------------
# Source / object lists
#-------------------------------------------------------------------------------
CFILES   := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES   := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
BINFILES := $(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))

OFILES     := $(addprefix $(BUILD)/,$(CPPFILES:.cpp=.o) $(CFILES:.c=.o) \
              $(SFILES:.s=.o) $(BINFILES:.bin=.o))
SRCVPATH   := $(CURDIR)/$(SOURCES)
OUTPUT     := $(CURDIR)/$(TARGET)
CIA_TARGET := $(TARGET).cia
CXI_TARGET := $(BUILD)/$(TARGET).cxi
CIA_RSF    := meta/cia.rsf

.SUFFIXES:

.PHONY: all 3dsx cia clean

all: 3dsx cia
3dsx: $(OUTPUT).3dsx
cia: $(CIA_TARGET)

$(BUILD):
	@mkdir -p $@

#-------------------------------------------------------------------------------
# Production targets
#-------------------------------------------------------------------------------
$(OUTPUT).elf: $(OFILES)
	@echo linking ELF ... $(notdir $@)
	$(CXX) $(LDFLAGS) $(OFILES) $(LIBPATHS) $(LIBS) -o $@

$(OUTPUT).smdh: $(APP_ICON)
	@echo building SMDH ... $(notdir $@)
	$(SMDHTOOL) --create "$(APP_TITLE)" "$(APP_DESCRIPTION)" \
		"$(APP_AUTHOR)" $< $@

$(OUTPUT).3dsx: $(OUTPUT).elf $(OUTPUT).smdh
	@echo linking 3DSX ... $(notdir $@)
	$(_3DSXTOOL) $(OUTPUT).elf $@ --smdh=$(OUTPUT).smdh

$(BUILD)/banner.bnr: $(CURDIR)/meta/banner.png $(CURDIR)/meta/banner_audio.wav | $(BUILD)
	@echo building banner ... $(notdir $@)
	$(BANNERTOOL) makebanner -i $< -a $(word 2,$^) -o $@

$(CXI_TARGET): $(OUTPUT).elf $(CIA_RSF) $(BUILD)/banner.bnr
	@echo packaging CXI ... $(notdir $@)
	$(MAKEROM) -f cxi -o $@ -rsf $(CIA_RSF) -target t -elf $(OUTPUT).elf \
		-icon $(CURDIR)/$(APP_ICON) \
		-banner $(BUILD)/banner.bnr \
		-DAPP_TITLE="$(APP_TITLE)" -DAPP_AUTHOR="$(APP_AUTHOR)" \
		-DAPP_VERSION="$(APP_VERSION)" \
		-DAPP_PRODUCT_CODE="$(APP_PRODUCT_CODE)" \
		-DAPP_UNIQUE_ID="$(APP_UNIQUE_ID)"

$(CIA_TARGET): $(CXI_TARGET)
	@echo packaging CIA ... $(notdir $@)
	$(MAKEROM) -f cia -o $@ -target t -i "$(CXI_TARGET):0:0"

#-------------------------------------------------------------------------------
# Compile rules (explicit, VPATH resolves source/ paths)
#-------------------------------------------------------------------------------
vpath %.cpp $(SRCVPATH)
vpath %.c   $(SRCVPATH)
vpath %.s   $(SRCVPATH)

$(BUILD)/%.o: %.cpp | $(BUILD)
	@echo compiling C++ ... $(notdir $<)
	$(CXX) $(CXXFLAGS) $(INCLUDE) -MMD -MP -MF $(BUILD)/$*.d -c $< -o $@

$(BUILD)/%.o: %.c | $(BUILD)
	@echo compiling C ... $(notdir $<)
	$(CC) $(CFLAGS) $(INCLUDE) -MMD -MP -MF $(BUILD)/$*.d -c $< -o $@

$(BUILD)/%.o: %.s | $(BUILD)
	@echo compiling ASM ... $(notdir $<)
	$(CC) $(ASFLAGS) -c $< -o $@

	@echo embedding ... $(notdir $<)
	$(OBJCOPY) -I binary -O elf32-littlearm -B arm $< $@

-include $(foreach o,$(OFILES),$(patsubst %.o,%.d,$(o)))

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).3dsx $(TARGET).elf $(TARGET).smdh \
	        $(CIA_TARGET) $(TARGET).map
