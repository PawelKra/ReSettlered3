# ReSettlered III: The Settlers III Ultimate Collection static recompilation.
#
#   make recomp                          build the x86-to-C recompiler
#   make GAME=game_data                  translate the modules and build build/resettlered3
#   make run GAME=game_data              build and launch

GAME ?= game_data
GEN ?= gen
BUILD ?= build
BIN := $(BUILD)/resettlered3

UNAME_S := $(shell uname -s)

ifeq ($(filter -j%,$(MAKEFLAGS)),)
MAKEFLAGS += -j$(shell sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 1)
endif

CC ?= cc
ifeq ($(UNAME_S),Darwin)
SDK_PATH := $(wildcard /Applications/Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk)
ifneq ($(SDK_PATH),)
SYSROOT := -isysroot $(SDK_PATH)
endif
PLATFORM_CFLAGS := $(SYSROOT) -mmacosx-version-min=14.0
PLATFORM_LIBS :=
else
SYSROOT :=
PLATFORM_CFLAGS :=
PLATFORM_LIBS := -ldl
endif
OPT ?= -O2
GEN_OPT ?= -O1
CFLAGS ?= -g
GEN_CFLAGS := $(PLATFORM_CFLAGS) -std=gnu11 -fno-strict-aliasing -fwrapv -MMD -MP
CFLAGS += $(PLATFORM_CFLAGS) -std=gnu11 -fno-strict-aliasing -fwrapv -MMD -MP
WARN := -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
GEN_WARN := -w

# ---- recompiler ----
RECOMP := $(BUILD)/recomp/recomp
RC_SRCS := $(wildcard recomp/*.c) common/pe.c common/sha256.c common/compat.c
RC_OBJS := $(RC_SRCS:%.c=$(BUILD)/rc/%.o)
CS_SRCS := $(wildcard third_party/capstone/*.c third_party/capstone/arch/X86/*.c)
CS_OBJS := $(patsubst %.c,$(BUILD)/%.o,$(CS_SRCS))
CS_FLAGS := -DCAPSTONE_HAS_X86 -DCAPSTONE_USE_SYS_DYN_MEM -Ithird_party/capstone/include

# ---- runtime ----
SDL_CFLAGS := $(shell pkg-config --cflags sdl3 2>/dev/null)
SDL_LIBS := $(shell pkg-config --libs sdl3 2>/dev/null)
ifeq ($(strip $(SDL_LIBS)),)
$(error SDL3 not found via pkg-config)
endif
VORBIS_CFLAGS := $(shell pkg-config --cflags vorbisfile 2>/dev/null)
VORBIS_LIBS := $(shell pkg-config --libs vorbisfile 2>/dev/null)
ifneq ($(strip $(VORBIS_LIBS)),)
VORBIS_CFLAGS += -DHAVE_VORBISFILE
endif
FFMPEG_CFLAGS := $(shell pkg-config --cflags libavformat libavcodec libswscale libswresample libavutil 2>/dev/null)
FFMPEG_LIBS := $(shell pkg-config --libs libavformat libavcodec libswscale libswresample libavutil 2>/dev/null)
ifneq ($(strip $(FFMPEG_LIBS)),)
FFMPEG_CFLAGS += -DHAVE_FFMPEG
endif
FREETYPE_CFLAGS := $(shell pkg-config --cflags freetype2 2>/dev/null)
FREETYPE_LIBS := $(shell pkg-config --libs freetype2 2>/dev/null)
ifneq ($(strip $(FREETYPE_LIBS)),)
FREETYPE_CFLAGS += -DHAVE_FREETYPE
endif

RT_SRCS := $(wildcard runtime/*.c runtime/win32/*.c patches/*.c) common/pe.c common/sha256.c common/compat.c
RT_OBJS := $(RT_SRCS:%.c=$(BUILD)/rt/%.o)
RT_CFLAGS := -Iruntime -Icommon -Ithird_party/stb $(VORBIS_CFLAGS) $(FFMPEG_CFLAGS) $(FREETYPE_CFLAGS)
LIBS := $(SDL_LIBS) $(VORBIS_LIBS) $(FFMPEG_LIBS) $(FREETYPE_LIBS) -lm -lpthread $(PLATFORM_LIBS)

BIN2C := $(BUILD)/tools/bin2c
FONTS := third_party/liberation-fonts/LiberationSans-Regular.ttf third_party/liberation-fonts/LiberationSans-Bold.ttf
FONT_OBJ := $(BUILD)/fonts.o

GEN_SRCS := $(wildcard $(GEN)/*.c $(GEN)/hot/code_*.c)
GEN_OBJS := $(GEN_SRCS:$(GEN)/%.c=$(BUILD)/gen/%.o)
GEN_STAMP := $(GEN)/.stamp

REV := $(shell git rev-parse --short HEAD 2>/dev/null || echo dev)
BUILD_TIME := $(shell date +%s)
VERSION_H := $(BUILD)/version.h

.PHONY: all recomp run app installer dmg maps clean clean-gen FORCE
all: $(RECOMP)
	@$(MAKE) --no-print-directory $(GEN_STAMP)
	@$(MAKE) --no-print-directory $(BIN)

FORCE:

$(VERSION_H): FORCE
	@mkdir -p $(dir $@)
	@printf '#define S4R_REVISION "%s"\n#define S4R_SHOWN "%s"\n#define S4R_REVISION_TIME 0LL\n#define S4R_BUILD_TIME %sLL\n' '$(REV)' '$(REV)' '$(BUILD_TIME)' > $@.tmp
	@cmp -s $@.tmp $@ && rm $@.tmp || mv $@.tmp $@

$(BUILD)/rt/runtime/version.o: $(VERSION_H)
$(BUILD)/rt/runtime/version.o: RT_CFLAGS += -I$(BUILD)

recomp: $(RECOMP)

$(GEN_STAMP): $(RC_SRCS) $(CS_SRCS) $(wildcard recomp/*.h common/*.h) $(wildcard config/*.json) | $(RECOMP)
	$(RECOMP) $(GAME) $(GEN) config
	@touch $@

$(RECOMP): $(RC_OBJS) $(CS_OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -o $@ $^

$(BUILD)/rc/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(OPT) $(CFLAGS) $(WARN) $(CS_FLAGS) -c -o $@ $<

$(BUILD)/third_party/%.o: third_party/%.c
	@mkdir -p $(dir $@)
	$(CC) $(OPT) $(CFLAGS) -w $(CS_FLAGS) -Ithird_party/capstone -c -o $@ $<

$(BIN2C): tools/bin2c.c
	@mkdir -p $(dir $@)
	$(CC) $(OPT) $(CFLAGS) -o $@ $<

$(BUILD)/fonts.c: $(BIN2C) $(FONTS)
	$(BIN2C) font_sans_regular third_party/liberation-fonts/LiberationSans-Regular.ttf > $@.tmp
	$(BIN2C) font_sans_bold third_party/liberation-fonts/LiberationSans-Bold.ttf >> $@.tmp
	mv $@.tmp $@

$(FONT_OBJ): $(BUILD)/fonts.c
	$(CC) $(OPT) $(PLATFORM_CFLAGS) -c -o $@ $<

$(BIN): $(RT_OBJS) $(GEN_OBJS) $(FONT_OBJ) $(BUILD)/rc/recomp/util.o $(BUILD)/rc/recomp/json.o
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -o $@ $^ $(LIBS)

$(BUILD)/rt/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(OPT) $(CFLAGS) $(WARN) $(RT_CFLAGS) $(SDL_CFLAGS) -c -o $@ $<

$(BUILD)/gen/%.o: $(GEN)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(GEN_OPT) $(GEN_CFLAGS) $(GEN_WARN) $(RT_CFLAGS) -I$(GEN) -MF $(@:.o=.d) -MT $@ -c -o $@.tmp $<
	@mv $@.tmp $@

run: all
	$(BIN) -g $(GAME)

RT_ARCHIVE := $(BUILD)/libresettlered3_rt.a
LIB_PROBE := $(BUILD)/libprobe
INSTALLER_APP := $(BUILD)/Install ReSettlered III.app
INSTALLER_DMG := $(BUILD)/ReSettlered-III-Installer.dmg

$(RT_ARCHIVE): $(RT_OBJS) $(FONT_OBJ) $(BUILD)/rc/recomp/util.o $(BUILD)/rc/recomp/json.o
	@mkdir -p $(dir $@)
	rm -f $@
	ar rcs $@ $^

$(LIB_PROBE):
	@mkdir -p $(dir $@)
	printf 'int main(void){return 0;}\n' | $(CC) $(SYSROOT) -x c - -o $@ $(LIBS)

app: all
	python3 tools/make_app.py $(BIN) $(GAME) "$(BUILD)/ReSettlered III.app"

installer: $(RECOMP) $(RT_ARCHIVE) $(LIB_PROBE)
	python3 tools/make_installer.py \
		--recomp $(RECOMP) \
		--rt-archive $(RT_ARCHIVE) \
		--lib-probe $(LIB_PROBE) \
		--out-app "$(INSTALLER_APP)"

dmg: $(RECOMP) $(RT_ARCHIVE) $(LIB_PROBE)
	python3 tools/make_installer.py \
		--recomp $(RECOMP) \
		--rt-archive $(RT_ARCHIVE) \
		--lib-probe $(LIB_PROBE) \
		--out-app "$(INSTALLER_APP)" \
		--dmg "$(INSTALLER_DMG)"

maps:
	python3 tools/install_maps.py --dest $(GAME)/Map/User

clean:
	rm -rf $(BUILD)

clean-gen:
	rm -rf $(GEN)

-include $(RC_OBJS:.o=.d) $(RT_OBJS:.o=.d) $(GEN_OBJS:.o=.d)
