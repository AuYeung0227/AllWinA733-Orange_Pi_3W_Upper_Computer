.DEFAULT_GOAL := all
.DELETE_ON_ERROR:
include build-aux/sources.mk

CC ?= cc
PKG_CONFIG ?= pkg-config
BUILD_DIR ?= build
TARGET := $(BUILD_DIR)/smartglass_upper
SCREEN_TARGET := $(BUILD_DIR)/smartglass_screen
# 使用与源码相同的对象子目录，升级时无需读取旧版扁平目录的 .d。
objects = $(patsubst %.c,$(BUILD_DIR)/obj/%.o,$(1))
SOURCES := $(RECEIVER_MAIN) $(ENV_CHECK) $(PROTOCOL) $(RECORDING) $(BLUEZ) $(ARCHIVE)
OBJECTS := $(call objects,$(SOURCES))
CORE_OBJECTS := $(call objects,$(PROTOCOL) $(RECORDING) $(ARCHIVE))
SCREEN_SOURCES := $(SCREEN_MAIN) $(SCREEN_FB) $(SCREEN_DRM) $(SCREEN_PANEL) $(SCREEN_ARCHIVE) $(WAV_LAYOUT) $(SCREEN_TOUCH) $(SCREEN_RECEIVER) $(SCREEN_PLAYBACK) $(SCREEN_ENROLL) $(SCREEN_DIALOGUE)
SCREEN_OBJECTS := $(call objects,$(SCREEN_SOURCES))
LAYOUT_CPPFLAGS := $(addprefix -I,$(HEADER_DIRS))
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

.PHONY: all examples screen analysis check check-screen check-analysis clean dependencies

ENROLL_TARGET := $(BUILD_DIR)/smartglass_enroll
ENROLL_OBJECTS := $(call objects,$(ENROLL_MAIN) $(ENROLL_CAPTURE) $(VOICE_STORE))
SQLITE_LIBS ?= -lsqlite3
JSON_LIBS ?= -ljson-c

all: $(TARGET) $(ENROLL_TARGET)

$(ENROLL_TARGET): $(ENROLL_OBJECTS) $(CORE_OBJECTS) $(call objects,$(BLUEZ))
	$(CC) $(LDFLAGS) $^ $(LDLIBS) $(SQLITE_LIBS) -o "$@"

screen: $(SCREEN_TARGET) $(ENROLL_TARGET)

analysis check-analysis:
	$(MAKE) -f Makefile.analysis $@ BUILD_DIR="$(BUILD_DIR)"

dependencies:
	@$(PKG_CONFIG) --exists $(PACKAGES) || { echo "请安装 pkg-config libdbus-1-dev libopus-dev"; exit 1; }

$(TARGET): $(OBJECTS)
	$(CC) $(LDFLAGS) $(OBJECTS) $(LDLIBS) -o "$@"

$(OBJECTS) $(ENROLL_OBJECTS): | dependencies
$(OBJECTS) $(ENROLL_OBJECTS): private LIB_CPPFLAGS += $(APP_CPPFLAGS)
$(call objects,$(SCREEN_DRM)): private LIB_CPPFLAGS += $(DRM_CPPFLAGS)
$(call objects,$(SCREEN_PANEL)): private LIB_CPPFLAGS += $(FT_CPPFLAGS)
$(call objects,$(SCREEN_PLAYBACK)): private LIB_CPPFLAGS += $(ALSA_CPPFLAGS)

$(BUILD_DIR)/obj/%.o: %.c build-aux/sources.mk
	@mkdir -p "$(@D)"
	$(CC) $(CPPFLAGS) $(LAYOUT_CPPFLAGS) $(LIB_CPPFLAGS) $(CFLAGS) $(WARNINGS) -MMD -MP -c "$<" -o "$@"

$(SCREEN_TARGET): $(SCREEN_OBJECTS)
	$(CC) $(LDFLAGS) $(SCREEN_OBJECTS) $(DRM_LDLIBS) $(FT_LDLIBS) $(ALSA_LDLIBS) $(SQLITE_LIBS) $(JSON_LIBS) -lutil -o "$@"

$(BUILD_DIR):
	mkdir -p "$@"

$(BUILD_DIR)/test_core: test/test_core.c $(CORE_OBJECTS)
	$(CC) $(CPPFLAGS) $(LAYOUT_CPPFLAGS) $(APP_CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) "$<" $(CORE_OBJECTS) $(LDLIBS) -o "$@"

$(BUILD_DIR)/test_archive: test/test_archive.c $(CORE_OBJECTS)
	$(CC) $(CPPFLAGS) $(LAYOUT_CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) -Wl,--wrap=fstatvfs "$<" $(CORE_OBJECTS) $(LDLIBS) -o "$@"

$(BUILD_DIR)/fake_bluez: test/fake_bluez.c | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(LAYOUT_CPPFLAGS) $(APP_CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) "$<" $(LDLIBS) -o "$@"

$(BUILD_DIR)/test_screen: test/test_screen.c $(call objects,$(SCREEN_FB))
	$(CC) $(CPPFLAGS) $(LAYOUT_CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) -Wl,--wrap=ioctl "$<" "$(call objects,$(SCREEN_FB))" -o "$@"

$(BUILD_DIR)/test_screen_touch: test/test_screen_touch.c $(call objects,$(SCREEN_TOUCH))
	$(CC) $(CPPFLAGS) $(LAYOUT_CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) "$<" "$(call objects,$(SCREEN_TOUCH))" -o "$@"

$(BUILD_DIR)/test_screen_receiver: test/test_screen_receiver.c $(call objects,$(SCREEN_RECEIVER))
	$(CC) $(CPPFLAGS) $(LAYOUT_CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) "$<" "$(call objects,$(SCREEN_RECEIVER))" -lutil -o "$@"

$(BUILD_DIR)/test_screen_playback: test/test_screen_playback.c $(call objects,$(SCREEN_ARCHIVE)) $(call objects,$(SCREEN_PLAYBACK)) $(call objects,$(WAV_LAYOUT)) $(call objects,$(SCREEN_DIALOGUE))
	$(CC) $(CPPFLAGS) $(LAYOUT_CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) "$<" "$(call objects,$(SCREEN_ARCHIVE))" "$(call objects,$(WAV_LAYOUT))" "$(call objects,$(SCREEN_PLAYBACK))" "$(call objects,$(SCREEN_DIALOGUE))" $(SQLITE_LIBS) $(JSON_LIBS) $(ALSA_LDLIBS) -o "$@"

$(BUILD_DIR)/test_enrollment: test/test_enrollment.c $(call objects,$(ENROLL_CAPTURE)) $(call objects,$(VOICE_STORE)) $(CORE_OBJECTS)
	$(CC) $(CPPFLAGS) $(LAYOUT_CPPFLAGS) $(APP_CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) $^ $(LDLIBS) $(SQLITE_LIBS) -o "$@"

check: $(TARGET) $(BUILD_DIR)/test_core $(BUILD_DIR)/test_archive $(BUILD_DIR)/fake_bluez $(ENROLL_TARGET) $(BUILD_DIR)/test_enrollment
	sh test/test_core.sh "$(BUILD_DIR)/test_enrollment"
	sh test/test_cli.sh "$(TARGET)"
	sh test/test_core.sh "$(BUILD_DIR)/test_core"
	sh test/test_core.sh "$(BUILD_DIR)/test_archive"
	dbus-run-session -- sh test/test_ble.sh "$(TARGET)" "$(BUILD_DIR)/fake_bluez"

check-screen: $(SCREEN_TARGET) $(TARGET) $(BUILD_DIR)/fake_bluez $(BUILD_DIR)/test_screen $(BUILD_DIR)/test_screen_touch $(BUILD_DIR)/test_screen_receiver $(BUILD_DIR)/test_screen_playback
	"$(SCREEN_TARGET)" --help >/dev/null
	"$(BUILD_DIR)/test_screen"
	"$(BUILD_DIR)/test_screen_touch"
	"$(BUILD_DIR)/test_screen_receiver"
	dbus-run-session -- sh test/test_screen_live.sh "$(BUILD_DIR)/test_screen_receiver" "$(TARGET)" "$(BUILD_DIR)/fake_bluez"
	sh test/test_screen_panel.sh "$(SCREEN_TARGET)" "$(SCREEN_FONT)" "$(BUILD_DIR)/test_screen_playback"

examples: $(BUILD_DIR)/wav_info

$(BUILD_DIR)/wav_info: $(WAV_EXAMPLE) $(call objects,$(WAV_LAYOUT)) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(LAYOUT_CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) $^ -o "$@"

# make clean 也能清除迁移前由本项目生成的同名对象与依赖文件。
LEGACY_OBJECTS := $(addprefix $(BUILD_DIR)/,$(notdir $(sort $(OBJECTS) $(ENROLL_OBJECTS) $(SCREEN_OBJECTS))))
clean:
	rm -f -- $(LEGACY_OBJECTS) $(LEGACY_OBJECTS:.o=.d) "$(BUILD_DIR)/wav_info"
	rm -f -- "$(BUILD_DIR)/test_enrollment" "$(BUILD_DIR)/libsmartglass_vip.so"
	rm -f -- $(ENROLL_OBJECTS) $(ENROLL_OBJECTS:.o=.d) "$(ENROLL_TARGET)"
	rm -f -- $(OBJECTS) $(OBJECTS:.o=.d) "$(TARGET)" "$(BUILD_DIR)/test_core" "$(BUILD_DIR)/test_archive" "$(BUILD_DIR)/fake_bluez"
	rm -f -- $(SCREEN_OBJECTS) $(SCREEN_OBJECTS:.o=.d) "$(SCREEN_TARGET)" "$(BUILD_DIR)/test_screen" "$(BUILD_DIR)/test_screen_touch" "$(BUILD_DIR)/test_screen_receiver" "$(BUILD_DIR)/test_screen_playback"
	$(MAKE) -f Makefile.analysis clean-analysis BUILD_DIR="$(BUILD_DIR)"

-include $(OBJECTS:.o=.d) $(SCREEN_OBJECTS:.o=.d) $(ENROLL_OBJECTS:.o=.d)
