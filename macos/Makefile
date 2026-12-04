# Aimon for macOS: clang and make, no Xcode project (docs/LAUNCH.md "macOS", CI: .github/workflows/macos.yml).
#   make            build/Aimon.app (arm64 and x86_64, ad-hoc signed)
#   make test       the headless test (pack loading, core stepping, the presence rules) on a real pack
#   make zip        Aimon-mac.zip
#   make clean
# Needs the Xcode command line tools (clang, sips, iconutil, codesign). Run from this directory.
CC       ?= clang
ARCHS    ?= arm64 x86_64
ARCHFLAGS = $(foreach a,$(ARCHS),-arch $(a))
MINOS    = -mmacosx-version-min=11.0
VERSION := $(shell sed -n 's/.*VIM_VERSION_RC_STR  *"\(.*\)"/\1/p' ../version.h)
CFLAGS   = -O2 -g -Wall -Wno-deprecated-declarations -I.. -I. $(ARCHFLAGS) $(MINOS)
APP      = build/Aimon.app
OBJ      = build/main.o build/AimonNet.o build/AimonPet.o build/aimon_logic.o build/tailmon_core.o

all: $(APP)

build/%.o: %.m $(wildcard *.h) ../tailmon_core.h
	@mkdir -p build
	$(CC) $(CFLAGS) -fobjc-arc -c $< -o $@

build/%.o: %.c aimon_logic.h ../tailmon_core.h
	@mkdir -p build
	$(CC) $(CFLAGS) -std=gnu11 -c $< -o $@

build/tailmon_core.o: ../tailmon_core.c ../tailmon_core.h
	@mkdir -p build
	$(CC) $(CFLAGS) -std=gnu11 -c $< -o $@

build/Aimon.icns: ../assets/icon/aimon-icon.png
	@mkdir -p build/Aimon.iconset
	@for s in 16 32 64 128 256 512; do \
	  sips -z $$s $$s $< --out build/Aimon.iconset/icon_$${s}x$${s}.png >/dev/null; \
	  sips -z $$((s*2)) $$((s*2)) $< --out build/Aimon.iconset/icon_$${s}x$${s}@2x.png >/dev/null; \
	done
	iconutil -c icns build/Aimon.iconset -o $@

$(APP): $(OBJ) Info.plist build/Aimon.icns
	$(RM) -r $(APP)
	mkdir -p $(APP)/Contents/MacOS $(APP)/Contents/Resources
	$(CC) $(ARCHFLAGS) $(MINOS) -o $(APP)/Contents/MacOS/Aimon $(OBJ) -framework Cocoa -framework CoreGraphics -lz -lm
	sed 's/@VERSION@/$(VERSION)/' Info.plist > $(APP)/Contents/Info.plist
	cp build/Aimon.icns $(APP)/Contents/Resources/Aimon.icns
	codesign --force --deep --sign - $(APP)
	@echo built $(APP) $(VERSION)

# the headless test: native architecture, the repository's real packs
PACK ?= ../assets/species/nyamo/pack/nyamo
test: build/test_core
	build/test_core $(PACK)-z.vtm $(PACK).clips 10
	build/test_core ../assets/species/dambi/pack/dambi-egg-z.vtm ../assets/species/dambi/pack/dambi-egg.clips 2

build/test_core: test_core.c aimon_logic.c aimon_logic.h ../tailmon_core.c ../tailmon_core.h
	@mkdir -p build
	$(CC) -std=gnu11 -O1 -Wall -I.. -I. -o $@ test_core.c aimon_logic.c ../tailmon_core.c -lz -lm

zip: $(APP)
	cd build && $(RM) ../Aimon-mac.zip && ditto -c -k --keepParent Aimon.app ../Aimon-mac.zip

clean:
	$(RM) -r build Aimon-mac.zip

.PHONY: all test zip clean
