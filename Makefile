# viquest. targets: all (default, debug + tests built) test lint smoke static release golden install clean
# CC, CFLAGS and LDFLAGS from the command line are honoured as given.
VERSION := 0.10.0
COMMIT ?= $(shell git rev-parse --short HEAD 2>/dev/null || echo unknown)
PREFIX ?= $(HOME)/.local

CORE := $(sort $(wildcard src/core/*.c))
TTY := $(sort $(wildcard src/tty/*.c))
DATA := $(sort $(wildcard data/*.scr))
HDR := $(sort $(wildcard src/core/*.h src/core/*.def src/tty/*.h))
GEN := build/world_src.c
STAMP := build/stamp

NEED := -std=c11 -D_DEFAULT_SOURCE -Isrc/core -DVIQUEST_VERSION='"$(VERSION)"' -DVIQUEST_COMMIT='"$(COMMIT)"'
WARN := -Wall -Wextra -Wshadow -Wvla -Wstrict-prototypes
DEBUG := -O1 -g -Werror -fsanitize=address,undefined -fno-omit-frame-pointer
CFLAGS ?= -O2

all: build/debug/viquest build/debug/viquest-test

# changes when the version, commit, compiler or flags do, so a binary never keeps an old stamp
$(STAMP): FORCE
	@mkdir -p build
	@echo '$(VERSION) $(COMMIT) $(CC) $(CFLAGS) $(LDFLAGS)' | cmp -s - $@ || echo '$(VERSION) $(COMMIT) $(CC) $(CFLAGS) $(LDFLAGS)' > $@
FORCE:

# the screens, embedded as a byte array. plain awk, so busybox can build it
$(GEN): $(DATA) tools/embed.awk
	@mkdir -p build
	awk -f tools/embed.awk $(DATA) > $@

build/debug/viquest: $(CORE) $(TTY) $(GEN) $(HDR) $(STAMP)
	@mkdir -p $(@D)
	$(CC) $(NEED) $(WARN) $(DEBUG) -o $@ $(CORE) $(TTY) $(GEN)

build/debug/viquest-test: $(CORE) test/test.c $(GEN) $(HDR) $(STAMP)
	@mkdir -p $(@D)
	$(CC) $(NEED) $(WARN) $(DEBUG) -o $@ $(CORE) test/test.c $(GEN)

build/release/viquest: $(CORE) $(TTY) $(GEN) $(HDR) $(STAMP)
	@mkdir -p $(@D)
	$(CC) $(NEED) $(WARN) $(CFLAGS) -o $@ $(CORE) $(TTY) $(GEN) $(LDFLAGS)

release: build/release/viquest

# one static binary at ./viquest. xos builds this with its own CC, CFLAGS, LDFLAGS and COMMIT
static: $(GEN)
	$(CC) $(NEED) $(WARN) $(CFLAGS) -o viquest $(CORE) $(TTY) $(GEN) $(if $(LDFLAGS),$(LDFLAGS),-static)

test: all
	build/debug/viquest-test test/golden.txt
	build/debug/viquest --selfcheck

lint:
	tools/lint.sh

smoke: all
	tools/smoke.sh

golden: all
	tools/golden.sh

install: release
	install -Dm755 build/release/viquest $(PREFIX)/bin/viquest

clean:
	rm -rf build viquest

.PHONY: all release static test lint smoke golden install clean FORCE
