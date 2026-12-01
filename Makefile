.DEFAULT_GOAL := all
.DELETE_ON_ERROR:

CC ?= cc
BUILD_DIR ?= build
TARGET := $(BUILD_DIR)/smartglass_upper
SOURCES := src/main.c src/env_check.c
OBJECTS := $(patsubst src/%.c,$(BUILD_DIR)/%.o,$(SOURCES))

CPPFLAGS += -D_POSIX_C_SOURCE=200809L -Iinclude
CFLAGS ?= -std=c11 -O2
WARNINGS := -Wall -Wextra -Wpedantic -Wformat=2 -Wshadow
RUNNER ?=

.PHONY: all check clean

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CC) $(LDFLAGS) $(OBJECTS) $(LDLIBS) -o "$@"

$(BUILD_DIR)/%.o: src/%.c | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -MMD -MP -c "$<" -o "$@"

$(BUILD_DIR):
	mkdir -p "$@"

check: $(TARGET)
	sh tests/test_cli.sh $(RUNNER) "./$(TARGET)"

clean:
	rm -f -- $(OBJECTS) $(OBJECTS:.o=.d) "$(TARGET)"

-include $(OBJECTS:.o=.d)
