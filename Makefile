.DEFAULT_GOAL := all
.DELETE_ON_ERROR:

CC ?= cc
PKG_CONFIG ?= pkg-config
BUILD_DIR ?= build
TARGET := $(BUILD_DIR)/smartglass_upper
SCREEN_TARGET := $(BUILD_DIR)/smartglass_screen
SCREEN_OBJECTS := $(addprefix $(BUILD_DIR)/,screen_main.o screen_fb.o screen_drm.o screen_panel.o screen_archive.o wav_layout.o screen_touch.o screen_receiver.o screen_playback.o screen_enroll.o screen_dialogue.o)
SOURCES := src/main.c src/env_check.c src/protocol.c src/recording.c src/ble.c src/archive.c
OBJECTS := $(patsubst src/%.c,$(BUILD_DIR)/%.o,$(SOURCES))
CORE_OBJECTS := $(BUILD_DIR)/protocol.o $(BUILD_DIR)/recording.o $(BUILD_DIR)/archive.o
PACKAGES := dbus-1 opus
CPPFLAGS += -D_POSIX_C_SOURCE=200809L -Iinclude
APP_CPPFLAGS = $(shell $(PKG_CONFIG) --cflags $(PACKAGES))
DRM_CPPFLAGS = $(shell $(PKG_CONFIG) --cflags libdrm)
DRM_LDLIBS = $(shell $(PKG_CONFIG) --libs libdrm)
FT_CPPFLAGS = $(shell $(PKG_CONFIG) --cflags freetype2)
FT_LDLIBS = $(shell $(PKG_CONFIG) --libs freetype2)
ALSA_CPPFLAGS = $(shell $(PKG_CONFIG) --cflags alsa)
ALSA_LDLIBS = $(shell $(PKG_CONFIG) --libs alsa)
SCREEN_FONT ?= /usr/share/fonts/truetype/wqy/wqy-zenhei.ttc
CFLAGS ?= -std=c11 -O2
WARNINGS := -Wall -Wextra -Wpedantic -Wformat=2 -Wshadow
LDLIBS += $(shell $(PKG_CONFIG) --libs $(PACKAGES)) -pthread

.PHONY: all screen analysis check check-screen check-analysis clean dependencies

ENROLL_TARGET := $(BUILD_DIR)/smartglass_enroll
ENROLL_OBJECTS := $(BUILD_DIR)/enroll_main.o $(BUILD_DIR)/enroll_capture.o $(BUILD_DIR)/voice_store.o
SQLITE_LIBS ?= -lsqlite3
JSON_LIBS ?= -ljson-c

all: $(TARGET) $(ENROLL_TARGET)

$(ENROLL_TARGET): $(ENROLL_OBJECTS) $(CORE_OBJECTS) $(BUILD_DIR)/ble.o
	$(CC) $(LDFLAGS) $^ $(LDLIBS) $(SQLITE_LIBS) -o "$@"

screen: $(SCREEN_TARGET) $(ENROLL_TARGET)

analysis check-analysis:
	$(MAKE) -f Makefile.analysis $@ BUILD_DIR="$(BUILD_DIR)"

dependencies:
	@$(PKG_CONFIG) --exists $(PACKAGES) || { echo "请安装 pkg-config libdbus-1-dev libopus-dev"; exit 1; }

$(TARGET): $(OBJECTS)
	$(CC) $(LDFLAGS) $(OBJECTS) $(LDLIBS) -o "$@"

$(BUILD_DIR)/%.o: src/%.c | $(BUILD_DIR) dependencies
	$(CC) $(CPPFLAGS) $(APP_CPPFLAGS) $(CFLAGS) $(WARNINGS) -MMD -MP -c "$<" -o "$@"

$(SCREEN_OBJECTS): $(BUILD_DIR)/%.o: src/%.c | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -MMD -MP -c "$<" -o "$@"

$(BUILD_DIR)/screen_drm.o: CPPFLAGS += $(DRM_CPPFLAGS)
$(BUILD_DIR)/screen_panel.o: CPPFLAGS += $(FT_CPPFLAGS)
$(BUILD_DIR)/screen_playback.o: CPPFLAGS += $(ALSA_CPPFLAGS)

$(SCREEN_TARGET): $(SCREEN_OBJECTS)
	$(CC) $(LDFLAGS) $(SCREEN_OBJECTS) $(DRM_LDLIBS) $(FT_LDLIBS) $(ALSA_LDLIBS) $(SQLITE_LIBS) $(JSON_LIBS) -lutil -o "$@"

$(BUILD_DIR):
	mkdir -p "$@"

$(BUILD_DIR)/test_core: tests/test_core.c $(CORE_OBJECTS)
	$(CC) $(CPPFLAGS) $(APP_CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) "$<" $(CORE_OBJECTS) $(LDLIBS) -o "$@"

$(BUILD_DIR)/test_archive: tests/test_archive.c $(CORE_OBJECTS)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) -Wl,--wrap=fstatvfs "$<" $(CORE_OBJECTS) $(LDLIBS) -o "$@"

$(BUILD_DIR)/fake_bluez: tests/fake_bluez.c
	$(CC) $(CPPFLAGS) $(APP_CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) "$<" $(LDLIBS) -o "$@"

$(BUILD_DIR)/test_screen: tests/test_screen.c $(BUILD_DIR)/screen_fb.o
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) -Wl,--wrap=ioctl "$<" "$(BUILD_DIR)/screen_fb.o" -o "$@"

$(BUILD_DIR)/test_screen_touch: tests/test_screen_touch.c $(BUILD_DIR)/screen_touch.o
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) "$<" "$(BUILD_DIR)/screen_touch.o" -o "$@"

$(BUILD_DIR)/test_screen_receiver: tests/test_screen_receiver.c $(BUILD_DIR)/screen_receiver.o
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) "$<" "$(BUILD_DIR)/screen_receiver.o" -lutil -o "$@"

$(BUILD_DIR)/test_screen_playback: tests/test_screen_playback.c $(BUILD_DIR)/screen_archive.o $(BUILD_DIR)/screen_playback.o $(BUILD_DIR)/wav_layout.o $(BUILD_DIR)/screen_dialogue.o
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) "$<" "$(BUILD_DIR)/screen_archive.o" "$(BUILD_DIR)/wav_layout.o" "$(BUILD_DIR)/screen_playback.o" "$(BUILD_DIR)/screen_dialogue.o" $(SQLITE_LIBS) $(JSON_LIBS) $(ALSA_LDLIBS) -o "$@"

$(BUILD_DIR)/test_enrollment: tests/test_enrollment.c $(BUILD_DIR)/enroll_capture.o $(BUILD_DIR)/voice_store.o $(CORE_OBJECTS)
	$(CC) $(CPPFLAGS) $(APP_CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) $^ $(LDLIBS) $(SQLITE_LIBS) -o "$@"

check: $(TARGET) $(BUILD_DIR)/test_core $(BUILD_DIR)/test_archive $(BUILD_DIR)/fake_bluez $(ENROLL_TARGET) $(BUILD_DIR)/test_enrollment
	sh tests/test_core.sh "./$(BUILD_DIR)/test_enrollment"
	sh tests/test_cli.sh "./$(TARGET)"
	sh tests/test_core.sh "./$(BUILD_DIR)/test_core"
	sh tests/test_core.sh "./$(BUILD_DIR)/test_archive"
	dbus-run-session -- sh tests/test_ble.sh "./$(TARGET)" "./$(BUILD_DIR)/fake_bluez"

check-screen: $(SCREEN_TARGET) $(TARGET) $(BUILD_DIR)/fake_bluez $(BUILD_DIR)/test_screen $(BUILD_DIR)/test_screen_touch $(BUILD_DIR)/test_screen_receiver $(BUILD_DIR)/test_screen_playback
	"./$(SCREEN_TARGET)" --help >/dev/null
	"./$(BUILD_DIR)/test_screen"
	"./$(BUILD_DIR)/test_screen_touch"
	"./$(BUILD_DIR)/test_screen_receiver"
	dbus-run-session -- sh tests/test_screen_live.sh "./$(BUILD_DIR)/test_screen_receiver" "./$(TARGET)" "./$(BUILD_DIR)/fake_bluez"
	sh tests/test_screen_panel.sh "./$(SCREEN_TARGET)" "$(SCREEN_FONT)" "./$(BUILD_DIR)/test_screen_playback"

clean:
	rm -f -- "$(BUILD_DIR)/test_enrollment" "$(BUILD_DIR)/libsmartglass_vip.so"
	rm -f -- $(ENROLL_OBJECTS) $(ENROLL_OBJECTS:.o=.d) "$(ENROLL_TARGET)"
	rm -f -- $(OBJECTS) $(OBJECTS:.o=.d) "$(TARGET)" "$(BUILD_DIR)/test_core" "$(BUILD_DIR)/test_archive" "$(BUILD_DIR)/fake_bluez"
	rm -f -- $(SCREEN_OBJECTS) $(SCREEN_OBJECTS:.o=.d) "$(SCREEN_TARGET)" "$(BUILD_DIR)/test_screen" "$(BUILD_DIR)/test_screen_touch" "$(BUILD_DIR)/test_screen_receiver" "$(BUILD_DIR)/test_screen_playback"
	$(MAKE) -f Makefile.analysis clean-analysis BUILD_DIR="$(BUILD_DIR)"

-include $(OBJECTS:.o=.d) $(SCREEN_OBJECTS:.o=.d) $(ENROLL_OBJECTS:.o=.d)
