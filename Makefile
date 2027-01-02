CC ?= cc
PREFIX ?= $(HOME)/.local/bin
DESTDIR ?=
UNAME_S := $(shell uname -s)

C_CFLAGS := -std=c11 -Wpedantic -Wall -Wextra -Werror -Isrc -Isrc/probe
OBJC_CFLAGS := -fobjc-arc -Wall -Wextra -Werror -Isrc -Isrc/probe

# -O2 measured as fast as -O3 for this workload (render-bound, no hot
# numeric loops) with a ~28% smaller binary; -O3 only unrolls formatting.
# No unwind tables for C: nothing throws/unwinds (atexit + signal flags restore
# the terminal); Objective-C keeps unwind tables for runtime exception safety.
OPT_OBJC_COMMON := -O2 -ffunction-sections -fdata-sections -fno-common
OPT_C_COMMON := $(OPT_OBJC_COMMON) -fno-unwind-tables -fno-asynchronous-unwind-tables

ifeq ($(UNAME_S),Darwin)
  HOST_MACOS_MAJOR := $(shell sw_vers -productVersion 2>/dev/null | cut -d. -f1)
  MACOSX_DEPLOYMENT_TARGET ?= $(if $(HOST_MACOS_MAJOR),$(HOST_MACOS_MAJOR),15).0
  PLATFORM_CFLAGS := -mmacosx-version-min=$(MACOSX_DEPLOYMENT_TARGET)
  PLATFORM_LDFLAGS := -mmacosx-version-min=$(MACOSX_DEPLOYMENT_TARGET) -framework IOKit -framework CoreFoundation -framework Foundation -framework SystemConfiguration -framework CoreWLAN -framework CoreGraphics -lobjc
  APPLE_SRC := src/probe/apple.m
  APPLE_OBJ := build/apple.o
  APPLE_TEST_OBJ := build/apple_test.o
  # Tune for the build machine's chip only when it is an M4 (the target
  # Mac mini); CI runners on older chips keep the generic arm64 baseline
  # so their smoke test can still execute the binary.
  HOST_CPU_BRAND := $(shell sysctl -n machdep.cpu.brand_string 2>/dev/null)
  ifneq (,$(findstring M4,$(HOST_CPU_BRAND)))
    PLATFORM_CFLAGS += -mcpu=apple-m4
  endif
  OPT_CFLAGS := $(OPT_C_COMMON) -flto
  OPT_OBJC_CFLAGS := $(OPT_OBJC_COMMON) -flto
  OPT_LDFLAGS := -flto -Wl,-dead_strip -Wl,-S
else
  PLATFORM_CFLAGS := -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE
  PLATFORM_LDFLAGS := -lm
  APPLE_SRC :=
  APPLE_OBJ :=
  APPLE_TEST_OBJ :=
  OPT_CFLAGS := $(OPT_C_COMMON) -flto=auto
  OPT_OBJC_CFLAGS := $(OPT_OBJC_COMMON) -flto=auto
  OPT_LDFLAGS := -flto=auto -Wl,--gc-sections -Wl,-s
endif

HDRS := \
	src/awake.h \
	src/cli.h \
	src/snapshot.h \
	src/strbuf.h \
	src/tui.h \
	src/probe/counter.h \
	src/probe/sampler.h \
	src/probe/sampler_internal.h \
	src/probe/term.h

PROBE_SAMPLER_SRCS := \
	src/probe/counter.c \
	src/probe/sampler_common.c \
	src/probe/sampler_cpu_mem.c \
	src/probe/sampler_gpu.c \
	src/probe/sampler_fan.c \
	src/probe/sampler_net.c \
	src/probe/sampler_disk.c

LIB_SRCS := \
	$(PROBE_SAMPLER_SRCS) \
	src/probe/term.c \
	src/cli.c \
	src/snapshot.c \
	src/tui.c

APP_SRCS := $(LIB_SRCS) src/main.c
AWAKE_SRCS := $(PROBE_SAMPLER_SRCS) src/snapshot.c src/awake.c
AWAKE_VERSION := $(shell awk '$$2 == "M4_MONITOR_VERSION" { gsub(/"/, "", $$3); print $$3 }' src/cli.h)

.PHONY: all test menubar install install-menubar uninstall uninstall-menubar clean

all: build/m4-monitor

ifeq ($(UNAME_S),Darwin)
EMBER_APP_DIR ?= $(HOME)/Applications
NADI_APP_DIR ?= $(HOME)/Applications
.PHONY: nadi install-nadi uninstall-nadi
# Keep the bundled helper portable across Macs, independent of local CLI tuning.
build/app-sampler: $(APP_SRCS) $(APPLE_SRC) $(HDRS) Makefile
	@mkdir -p build
	$(CC) $(OBJC_CFLAGS) -mmacosx-version-min=14.0 -O2 -c $(APPLE_SRC) -o build/app-apple.o
	$(CC) $(C_CFLAGS) -mmacosx-version-min=14.0 -O2 $(APP_SRCS) build/app-apple.o $(filter-out -mmacosx-version-min=%,$(PLATFORM_LDFLAGS)) -o $@

nadi: build/app-sampler
	@sh dashboard/bundle.sh build build "$(AWAKE_VERSION)"

install-nadi: nadi
	@sh dashboard/bundle.sh install "$(DESTDIR)$(NADI_APP_DIR)"

uninstall-nadi:
	@sh dashboard/bundle.sh uninstall "$(DESTDIR)$(NADI_APP_DIR)"

MENUBAR_LDFLAGS := $(PLATFORM_LDFLAGS) -framework AppKit -framework QuartzCore

build/apple.o: $(APPLE_SRC) $(HDRS)
	@mkdir -p build
	$(CC) $(OBJC_CFLAGS) $(PLATFORM_CFLAGS) $(OPT_OBJC_CFLAGS) $(CFLAGS) -c $(APPLE_SRC) -o $@

build/apple_test.o: $(APPLE_SRC) $(HDRS)
	@mkdir -p build
	$(CC) $(OBJC_CFLAGS) $(PLATFORM_CFLAGS) -O1 -g -fsanitize=address,undefined $(CFLAGS) -c $(APPLE_SRC) -o $@

build/awake_app.o: src/menubar/awake_app.m $(HDRS)
	@mkdir -p build
	$(CC) $(OBJC_CFLAGS) $(PLATFORM_CFLAGS) $(OPT_OBJC_CFLAGS) $(CFLAGS) -c src/menubar/awake_app.m -o $@

build/ember: $(AWAKE_SRCS) $(APPLE_OBJ) build/awake_app.o $(HDRS)
	@mkdir -p build
	$(CC) $(C_CFLAGS) $(PLATFORM_CFLAGS) $(OPT_CFLAGS) $(CFLAGS) $(AWAKE_SRCS) $(APPLE_OBJ) build/awake_app.o $(MENUBAR_LDFLAGS) $(OPT_LDFLAGS) $(LDFLAGS) -o $@

menubar: build/ember build/app-sampler src/menubar/Info.plist.in src/menubar/Ember.icns
	@mkdir -p "build/Ember.app/Contents/MacOS"
	@mkdir -p "build/Ember.app/Contents/Resources"
	@cp src/menubar/Ember.icns "build/Ember.app/Contents/Resources/Ember.icns"
	@mkdir -p "build/Ember.app/Contents/Helpers"
	@install -m 755 build/app-sampler "build/Ember.app/Contents/Helpers/m4-monitor"
	@cp build/ember "build/Ember.app/Contents/MacOS/ember"
	@chmod 755 "build/Ember.app/Contents/MacOS/ember"
	@sed -e 's/@VERSION@/$(AWAKE_VERSION)/g' -e 's/@MIN_MACOS@/$(MACOSX_DEPLOYMENT_TARGET)/g' \
		src/menubar/Info.plist.in > "build/Ember.app/Contents/Info.plist"
	@echo "Built build/Ember.app"

.PHONY: test-ember
test-ember: $(APPLE_OBJ)
	$(CC) $(OBJC_CFLAGS) $(PLATFORM_CFLAGS) -c test/ember_integration.m -o build/ember_integration.o
	$(CC) $(C_CFLAGS) $(PLATFORM_CFLAGS) $(AWAKE_SRCS) $(APPLE_OBJ) build/ember_integration.o $(MENUBAR_LDFLAGS) $(OPT_LDFLAGS) -o build/ember_integration
	./build/ember_integration

install-menubar: menubar
	@mkdir -p "$(DESTDIR)$(EMBER_APP_DIR)"
	@test ! -L "$(DESTDIR)$(EMBER_APP_DIR)/Ember.app" || { echo "Refusing Ember.app symlink" >&2; exit 1; }
	@if [ -e "$(DESTDIR)$(EMBER_APP_DIR)/Ember.app" ]; then \
		bid="$$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$(DESTDIR)$(EMBER_APP_DIR)/Ember.app/Contents/Info.plist" 2>/dev/null || true)"; \
		if [ "$$bid" != "io.github.mun1r.ember" ]; then \
			echo "Refusing to overwrite non-Ember app at $(DESTDIR)$(EMBER_APP_DIR)/Ember.app" >&2; \
			exit 1; \
		fi; \
	fi
	@set -e; dir="$(DESTDIR)$(EMBER_APP_DIR)"; target="$$dir/Ember.app"; \
		stage=$$(mktemp -d "$$dir/.Ember.XXXXXXXX"); \
		cp -R build/Ember.app "$$stage/new"; \
		if [ -e "$$target" ]; then mv "$$target" "$$stage/old"; fi; \
		if ! mv "$$stage/new" "$$target"; then \
			echo "Installation failed. Restoring from $$stage" >&2; \
			if [ -d "$$stage/old" ]; then mv "$$stage/old" "$$target"; fi; exit 1; \
		fi; \
		rm -rf "$$stage"
	@echo "Installed $(DESTDIR)$(EMBER_APP_DIR)/Ember.app"

uninstall-menubar:
	@test ! -L "$(DESTDIR)$(EMBER_APP_DIR)/Ember.app" || { echo "Refusing Ember.app symlink" >&2; exit 1; }
	@if [ -e "$(DESTDIR)$(EMBER_APP_DIR)/Ember.app" ]; then \
		bid="$$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$(DESTDIR)$(EMBER_APP_DIR)/Ember.app/Contents/Info.plist" 2>/dev/null || true)"; \
		if [ "$$bid" != "io.github.mun1r.ember" ]; then \
			echo "Refusing to remove non-Ember app at $(DESTDIR)$(EMBER_APP_DIR)/Ember.app" >&2; \
			exit 1; \
		fi; \
		rm -rf "$(DESTDIR)$(EMBER_APP_DIR)/Ember.app" && echo "Removed $(DESTDIR)$(EMBER_APP_DIR)/Ember.app"; \
	fi
else
menubar:
	@echo "Ember.app is macOS-only (AppKit/IOKit)." >&2
	@exit 1

install-menubar:
	@echo "Ember.app is macOS-only (AppKit/IOKit)." >&2
	@exit 1

uninstall-menubar:
	@echo "Ember.app is macOS-only (nothing to remove)."
endif

build/m4-monitor: $(APP_SRCS) $(APPLE_OBJ) $(HDRS)
	@mkdir -p build
	$(CC) $(C_CFLAGS) $(PLATFORM_CFLAGS) $(OPT_CFLAGS) $(CFLAGS) $(APP_SRCS) $(APPLE_OBJ) $(PLATFORM_LDFLAGS) $(OPT_LDFLAGS) $(LDFLAGS) -o $@

test: $(LIB_SRCS) $(AWAKE_SRCS) $(APPLE_TEST_OBJ) $(HDRS) test/counter_test.c test/monitor_test.c test/awake_test.c
	@mkdir -p build
	$(CC) $(C_CFLAGS) $(PLATFORM_CFLAGS) -O1 -g -fsanitize=address,undefined $(CFLAGS) \
		test/counter_test.c src/probe/counter.c $(LDFLAGS) -o build/counter_test
	./build/counter_test
	$(CC) $(C_CFLAGS) $(PLATFORM_CFLAGS) -O1 -g -fsanitize=address,undefined $(CFLAGS) \
		test/monitor_test.c $(LIB_SRCS) $(APPLE_TEST_OBJ) $(PLATFORM_LDFLAGS) $(LDFLAGS) -o build/monitor_test
	./build/monitor_test
	$(CC) $(C_CFLAGS) $(PLATFORM_CFLAGS) -O1 -g -fsanitize=address,undefined $(CFLAGS) \
		test/awake_test.c $(AWAKE_SRCS) $(APPLE_TEST_OBJ) $(PLATFORM_LDFLAGS) $(LDFLAGS) -o build/awake_test
	./build/awake_test

install: build/m4-monitor
	@mkdir -p "$(DESTDIR)$(PREFIX)"
	@cp build/m4-monitor "$(DESTDIR)$(PREFIX)/.m4-monitor.tmp.$$$$" && \
		chmod 755 "$(DESTDIR)$(PREFIX)/.m4-monitor.tmp.$$$$" && \
		mv -f "$(DESTDIR)$(PREFIX)/.m4-monitor.tmp.$$$$" "$(DESTDIR)$(PREFIX)/m4-monitor"
	@echo "Installed $(DESTDIR)$(PREFIX)/m4-monitor"

uninstall:
	@rm -f "$(DESTDIR)$(PREFIX)/m4-monitor" && echo "Removed $(DESTDIR)$(PREFIX)/m4-monitor"

clean:
	rm -rf build
