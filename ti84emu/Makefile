CC ?= gcc
AR ?= ar
RANLIB ?= ranlib
PKG_CONFIG ?= pkg-config

EMU_DIR := third_party/tilem-emu
BUILD_DIR := build
SRC_DIR := src
INSTALL_DIR ?= $(HOME)/.local/bin

CFLAGS ?= -O2 -Wall -Wextra
EMU_CFLAGS := -O2 -DHAVE_CONFIG_H -I$(SRC_DIR) -I$(EMU_DIR)
CLI_CFLAGS := $(CFLAGS) -DHAVE_CONFIG_H -I$(SRC_DIR) -I$(EMU_DIR) \
	$(shell $(PKG_CONFIG) --cflags libpng tifiles2)
CLI_LDFLAGS := $(shell $(PKG_CONFIG) --libs libpng tifiles2) -lm

EMU_SRCS := \
	$(EMU_DIR)/calcs.c \
	$(EMU_DIR)/z80.c \
	$(EMU_DIR)/state.c \
	$(EMU_DIR)/rom.c \
	$(EMU_DIR)/flash.c \
	$(EMU_DIR)/link.c \
	$(EMU_DIR)/keypad.c \
	$(EMU_DIR)/lcd.c \
	$(EMU_DIR)/cert.c \
	$(EMU_DIR)/md5.c \
	$(EMU_DIR)/timers.c \
	$(EMU_DIR)/monolcd.c \
	$(EMU_DIR)/graylcd.c \
	$(EMU_DIR)/grayimage.c \
	$(EMU_DIR)/graycolor.c \
	$(wildcard $(EMU_DIR)/x1/*.c) \
	$(wildcard $(EMU_DIR)/x2/*.c) \
	$(wildcard $(EMU_DIR)/x3/*.c) \
	$(wildcard $(EMU_DIR)/x4/*.c) \
	$(wildcard $(EMU_DIR)/x5/*.c) \
	$(wildcard $(EMU_DIR)/x6/*.c) \
	$(wildcard $(EMU_DIR)/x7/*.c) \
	$(wildcard $(EMU_DIR)/xn/*.c) \
	$(wildcard $(EMU_DIR)/xp/*.c) \
	$(wildcard $(EMU_DIR)/xs/*.c) \
	$(wildcard $(EMU_DIR)/xz/*.c)

EMU_OBJS := $(patsubst $(EMU_DIR)/%.c,$(BUILD_DIR)/emu/%.o,$(EMU_SRCS))
CLI_SRCS := $(SRC_DIR)/main.c $(SRC_DIR)/keys.c $(SRC_DIR)/screen.c $(SRC_DIR)/ti8xp.c
CLI_OBJS := $(patsubst $(SRC_DIR)/%.c,$(BUILD_DIR)/cli/%.o,$(CLI_SRCS))

TARGET := $(BUILD_DIR)/ti84emu
CORE_LIB := $(BUILD_DIR)/libtilemcore.a

.PHONY: all clean install test

all: $(TARGET)

$(BUILD_DIR)/emu/%.o: $(EMU_DIR)/%.c $(SRC_DIR)/config.h
	@mkdir -p $(dir $@)
	$(CC) $(EMU_CFLAGS) -c $< -o $@

$(CORE_LIB): $(EMU_OBJS)
	$(AR) rcs $@ $^
	$(RANLIB) $@

$(BUILD_DIR)/cli/%.o: $(SRC_DIR)/%.c $(SRC_DIR)/config.h $(SRC_DIR)/keys.h $(SRC_DIR)/screen.h $(SRC_DIR)/ti8xp.h
	@mkdir -p $(dir $@)
	$(CC) $(CLI_CFLAGS) -c $< -o $@

$(TARGET): $(CLI_OBJS) $(CORE_LIB)
	$(CC) -o $@ $(CLI_OBJS) $(CORE_LIB) $(CLI_LDFLAGS)

install: $(TARGET)
	@mkdir -p $(INSTALL_DIR)
	install -m 0755 $(TARGET) $(INSTALL_DIR)/ti84emu

test: $(TARGET)
	env -u BASH_ENV ./tests/run-tests.sh

clean:
	rm -rf $(BUILD_DIR)
