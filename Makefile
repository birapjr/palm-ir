CC ?= cc
CFLAGS ?= -O2
WARN = -std=c11 -Wall -Wextra -Wpedantic

HOST_OS := $(shell uname -s 2>/dev/null || echo Unknown)
ifeq ($(HOST_OS),Darwin)
PALM_IR := build/palm-ir-aarch64
else
PALM_IR := build/palm-ir
endif

.PHONY: all test clean palm-ir linux
ifneq ($(filter Darwin Linux,$(HOST_OS)),)
all: $(PALM_IR) build/palm-ir-service
else
all: test_ir_decode
endif

IR_SRCS := $(wildcard src/*.c)
IR_HEADERS := $(wildcard src/*.h)
UNIT_TESTS := test_keymap test_ir_decode test_ir_keys test_ir_text test_ir_tty_keys test_ir_profile
TEST_BINS := $(addprefix build/,$(UNIT_TESTS))

build:
	mkdir -p $@

linux palm-ir: $(PALM_IR)

ifeq ($(HOST_OS),Darwin)
TOOLCHAIN_DIR := /private/tmp/palm-keyboard-toolchain
ZIG_ARCH := $(subst x86_64,x64,$(shell uname -m))
ZIG_PACKAGE := @ryoppippi/zig-darwin-$(ZIG_ARCH)
ZIG := $(TOOLCHAIN_DIR)/node_modules/$(ZIG_PACKAGE)/zig
ZIG_LOCAL_CACHE_DIR ?= /private/tmp/palm-keyboard-zig-local
ZIG_GLOBAL_CACHE_DIR ?= /private/tmp/palm-keyboard-zig-cache

$(ZIG):
	npm install --prefix "$(TOOLCHAIN_DIR)" --save-exact $(ZIG_PACKAGE)@0.14.0-dev.2456

$(PALM_IR): $(IR_SRCS) $(IR_HEADERS) Makefile | build $(ZIG)
	ZIG_LOCAL_CACHE_DIR="$(ZIG_LOCAL_CACHE_DIR)" ZIG_GLOBAL_CACHE_DIR="$(ZIG_GLOBAL_CACHE_DIR)" \
		"$(ZIG)" cc -target aarch64-linux-gnu.2.17 -Os -s -Werror $(WARN) \
		-o $@ $(IR_SRCS) -ldl -lutil
else
$(PALM_IR): $(IR_SRCS) $(IR_HEADERS) Makefile | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(LDFLAGS) -o $@ $(IR_SRCS) $(LDLIBS) -ldl -lutil
endif

build/palm-ir-service: scripts/palm-ir-service | build
	install -m 755 $< $@

.PHONY: $(UNIT_TESTS)
$(UNIT_TESTS): %: build/%

build/test_keymap: src/keymap.c src/palm_keymap.h
build/test_ir_decode: src/ir_decode.c src/ir_decode.h src/lirc_capture.h
build/test_ir_keys: src/ir_keys.c src/ir_decode.c src/keymap.c src/ir_keys.h src/palm_keymap.h src/ir_decode.h src/lirc_capture.h
build/test_ir_text: src/ir_text.c src/ir_text.h
build/test_ir_tty_keys: src/ir_tty_keys.c src/ir_text.c src/ir_tty_keys.h src/ir_text.h
build/test_ir_profile: src/ir_profile.c src/ir_profile.h src/lirc_capture.h

$(TEST_BINS): build/%: tests/%.c | build
	$(CC) -Isrc $(CPPFLAGS) $(CFLAGS) $(WARN) $(LDFLAGS) -o $@ $(filter %.c,$^) $(LDLIBS)

test: $(TEST_BINS) $(PALM_IR)
	build/test_keymap
	build/test_ir_decode
	build/test_ir_keys tests/palm-first-row.tsv tests/palm-repeat-six.tsv tests/palm-qwerty-row.tsv \
		tests/palm-repeat-u.tsv tests/palm-repeat-yiop.tsv tests/palm-repeat-k.tsv \
		tests/palm-semicolon-apostrophe.tsv tests/palm-bottom-row.tsv tests/palm-repeat-v.tsv \
		tests/palm-arrows.tsv tests/palm-repeat-up-down.tsv tests/palm-right-shift.tsv tests/palm-b-altgr.tsv \
		tests/palm-repeat-enter.tsv tests/palm-repeat-slash.tsv tests/palm-repeat-m.tsv
	build/test_ir_text
	build/test_ir_tty_keys
	build/test_ir_profile
	@test "$$($(PALM_IR) --list-keys | wc -l)" -eq 64
	@trace=$$($(PALM_IR) --read tests/palm-qwerty-joined.mode2) && \
		printf '%s\n' "$$trace" | awk 'BEGIN { split("Q W E R T Y U I O P LEFTBRACE RIGHTBRACE BACKSLASH", keys) } \
		{ edge = NR % 2 ? "down" : "up"; if (!index($$0, " " keys[int((NR + 1) / 2)] " " edge " (")) exit 1 } \
		END { if (NR != 26) exit 1 }' && echo 'QWERTY replay with joined backslash press and release passed'
	@trace=$$($(PALM_IR) --read tests/palm-A-both.mode2) && \
	labels=$$(printf '%s\n' "$$trace" | sed 's/^.* -> //') && \
	down='A down (0x1c)' && \
	expected=$$(printf '%s\n' "$$down" "$$down" "$$down" "$$down" 'A up (0x9c)') && \
	test "$$labels" = "$$expected" && echo 'Cardputer A press and release replay passed'

clean:
	$(RM) -r build
