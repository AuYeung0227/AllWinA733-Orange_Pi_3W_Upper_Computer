.DEFAULT_GOAL := all
.DELETE_ON_ERROR:

CC ?= cc
PKG_CONFIG ?= pkg-config
BUILD_DIR ?= build
TARGET := $(BUILD_DIR)/smartglass_upper
SOURCES := src/main.c src/env_check.c src/protocol.c src/recording.c src/ble.c src/archive.c
OBJECTS := $(patsubst src/%.c,$(BUILD_DIR)/%.o,$(SOURCES))
CORE_OBJECTS := $(BUILD_DIR)/protocol.o $(BUILD_DIR)/recording.o $(BUILD_DIR)/archive.o
PACKAGES := dbus-1 opus
CPPFLAGS += -D_POSIX_C_SOURCE=200809L -Iinclude $(shell $(PKG_CONFIG) --cflags $(PACKAGES))
CFLAGS ?= -std=c11 -O2
WARNINGS := -Wall -Wextra -Wpedantic -Wformat=2 -Wshadow
LDLIBS += $(shell $(PKG_CONFIG) --libs $(PACKAGES)) -pthread

.PHONY: all check clean dependencies

all: $(TARGET)

dependencies:
	@$(PKG_CONFIG) --exists $(PACKAGES) || { echo "请安装 pkg-config libdbus-1-dev libopus-dev"; exit 1; }

$(TARGET): $(OBJECTS)
	$(CC) $(LDFLAGS) $(OBJECTS) $(LDLIBS) -o "$@"

$(BUILD_DIR)/%.o: src/%.c | $(BUILD_DIR) dependencies
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -MMD -MP -c "$<" -o "$@"

$(BUILD_DIR):
	mkdir -p "$@"

$(BUILD_DIR)/test_core: tests/test_core.c $(CORE_OBJECTS)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) "$<" $(CORE_OBJECTS) $(LDLIBS) -o "$@"

$(BUILD_DIR)/test_archive: tests/test_archive.c $(CORE_OBJECTS)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) -Wl,--wrap=fstatvfs "$<" $(CORE_OBJECTS) $(LDLIBS) -o "$@"

$(BUILD_DIR)/fake_bluez: tests/fake_bluez.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) "$<" $(LDLIBS) -o "$@"

check: $(TARGET) $(BUILD_DIR)/test_core $(BUILD_DIR)/test_archive $(BUILD_DIR)/fake_bluez
	sh tests/test_cli.sh "./$(TARGET)"
	sh tests/test_core.sh "./$(BUILD_DIR)/test_core"
	sh tests/test_core.sh "./$(BUILD_DIR)/test_archive"
	dbus-run-session -- sh tests/test_ble.sh "./$(TARGET)" "./$(BUILD_DIR)/fake_bluez"

clean:
	rm -f -- $(OBJECTS) $(OBJECTS:.o=.d) "$(TARGET)" "$(BUILD_DIR)/test_core" "$(BUILD_DIR)/test_archive" "$(BUILD_DIR)/fake_bluez"

-include $(OBJECTS:.o=.d)
