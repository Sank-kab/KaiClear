# SPDX-License-Identifier: GPL-2.0-only
# KaiClear — Standalone Switch 2 Error Report (erpt) Inspector & Cleaner for kaiHEN
ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment (build inside ounce-devkit Docker image)")
endif

TARGET  := kaiclear
BUILD   := build
PREFIX  := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
include $(DEVKITPRO)/libounce/switch2_cpu.mk

ARCH    := $(SWITCH2_CPU) -mtp=soft -fPIE
CFLAGS  := $(ARCH) -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-function -Wno-format-truncation \
           -Wstack-usage=16384 -ffunction-sections -fdata-sections -MMD -MP \
           -D__SWITCH__ -D__SWITCH2__ \
           -I$(DEVKITPRO)/portlibs/switch2/include -I$(DEVKITPRO)/libounce/include -Isource
LDFLAGS := $(ARCH) -specs=$(DEVKITPRO)/libounce/switch.specs -Wl,--gc-sections
LIBS    := -L$(DEVKITPRO)/portlibs/switch2/lib -L$(DEVKITPRO)/libounce/lib -lkaihen -lnx

SRCS    := source/main.c source/erpt_client.c
OBJS    := $(patsubst source/%.c,$(BUILD)/%.o,$(SRCS))
DEPS    := $(OBJS:.o=.d)

all: $(TARGET).nro

-include $(DEPS)

$(BUILD):
	mkdir -p $@

$(BUILD)/%.o: source/%.c | $(BUILD)
	$(PREFIX)gcc $(CFLAGS) -c $< -o $@

$(BUILD)/$(TARGET).elf: $(OBJS)
	$(PREFIX)gcc $(LDFLAGS) $^ $(LIBS) -o $@

$(BUILD)/$(TARGET).nacp: Makefile | $(BUILD)
	$(DEVKITPRO)/tools/bin/nacptool --create "KaiClear" "sank-kab" "0.1.0-beta" $@

$(TARGET).nro: $(BUILD)/$(TARGET).elf $(BUILD)/$(TARGET).nacp
	$(DEVKITPRO)/tools/bin/elf2nro $< $@ --nacp=$(BUILD)/$(TARGET).nacp

clean:
	rm -rf $(BUILD) $(TARGET).nro

.PHONY: all clean
