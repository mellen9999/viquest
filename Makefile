# viquest. targets: all (default, debug + tests built) test lint smoke static release golden terms install uninstall clean
# CC, CFLAGS and LDFLAGS from the command line are honoured as given.
VERSION := 1.1.6
# the commit a build came from. a release tarball carries it in .commit (git archive writes it there), and that
# is read before git is asked: a tarball unpacked inside some other repo must not take that repo's commit
COMMIT ?= $(shell c=$$(grep -xE '[0-9a-f]{40}' .commit 2>/dev/null | cut -c1-7); [ -n "$$c" ] && echo "$$c" || git rev-parse --short HEAD 2>/dev/null || echo unknown)
# make install PREFIX=/usr DESTDIR=/some/root is how a package is put together
PREFIX ?= $(HOME)/.local
BINDIR ?= $(PREFIX)/bin
MANDIR ?= $(PREFIX)/share/man

CORE := $(sort $(wildcard src/core/*.c))
TTY := $(sort $(wildcard src/tty/*.c))
DATA := $(sort $(wildcard data/*.scr))
HDR := $(sort $(wildcard src/core/*.h src/core/*.def src/tty/*.h))
GEN := build/world_src.c
STAMP := build/stamp

NEED := -std=c11 -D_DEFAULT_SOURCE -Isrc/core -DVIQUEST_VERSION='"$(VERSION)"' -DVIQUEST_COMMIT='"$(COMMIT)"'
WARN := -Wall -Wextra -Wshadow -Wvla -Wstrict-prototypes
# the sanitizers, where the compiler can link them. a libc that ships none (musl) runs the same tests without.
# asked once, and only by a target that builds for the tests. no-recover: what is undefined ends the run there,
# or it would be one line among the tests' own and the run would still end well
SAN = $(eval SAN := $(shell mkdir -p build && echo 'int main(void) { return 0; }' | $(CC) -fsanitize=address,undefined -fno-sanitize-recover=all -x c -o build/san - 2>/dev/null && echo -fsanitize=address,undefined -fno-sanitize-recover=all))$(SAN)
DEBUG = -O1 -g -Werror $(SAN) -fno-omit-frame-pointer
# with no flags given, a build is hardened as a distro's own flags would harden it, where the compiler and the
# linker know how: checked copies, a guarded stack, nothing left writable that the loader can seal. asked once
HARD_C := -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fstack-clash-protection
HARD_LD := -Wl,-z,relro,-z,now
HARD = $(eval HARD := $(shell mkdir -p build && echo 'int main(void) { return 0; }' | $(CC) -O2 -Werror $(HARD_C) -x c -o build/hard - $(HARD_LD) 2>/dev/null && echo yes))$(HARD)
CFLAGS ?= -O2 $(if $(HARD),$(HARD_C))

all: build/debug/viquest build/debug/viquest-test build/debug/viquest-pty

# changes when the version, commit, compiler or flags do, so a binary never keeps an old stamp
$(STAMP): FORCE
	@mkdir -p build
	@[ "$$(cat $@ 2>/dev/null)" = '$(VERSION) $(COMMIT) $(CC) $(CFLAGS) $(LDFLAGS)' ] || echo '$(VERSION) $(COMMIT) $(CC) $(CFLAGS) $(LDFLAGS)' > $@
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

# the far end of the wire, for the tests: terminals tmux cannot pretend to be
build/debug/viquest-pty: test/pty.c src/tty/tier.c src/tty/tier.h $(STAMP)
	@mkdir -p $(@D)
	$(CC) -std=c11 -Isrc/tty $(WARN) $(DEBUG) -o $@ test/pty.c src/tty/tier.c

build/release/viquest: $(CORE) $(TTY) $(GEN) $(HDR) $(STAMP)
	@mkdir -p $(@D)
	$(CC) $(NEED) $(WARN) $(CFLAGS) -o $@ $(CORE) $(TTY) $(GEN) $(if $(LDFLAGS),$(LDFLAGS),$(if $(HARD),$(HARD_LD)))

release: build/release/viquest

# one static binary at ./viquest. xos builds this with its own CC, CFLAGS, LDFLAGS and COMMIT
static: $(GEN)
	$(CC) $(NEED) $(WARN) $(CFLAGS) -o viquest $(CORE) $(TTY) $(GEN) $(if $(LDFLAGS),$(LDFLAGS),-static)

# vim's answers are 30 MB and only the tests read them, so a release tarball leaves them out
test: all
	@[ -f test/golden.txt ] || { echo "viquest: test/golden.txt (vim's answers) is not in a release tarball. clone the repo to run the tests. a build proves itself without them: viquest --selfcheck" >&2; exit 1; }
	@[ -n '$(SAN)' ] || echo "viquest: this compiler links no sanitizers. the tests run without them" >&2
	build/debug/viquest-test test/golden.txt
	build/debug/viquest --selfcheck
	build/debug/viquest-pty build/debug/viquest test/terms.txt

lint:
	tools/lint.sh

smoke: all
	tools/smoke.sh

golden: all
	tools/golden.sh

# the terminfo database's word on DEC's terminals and wyse's, recorded again
terms:
	tools/terms.sh > test/terms.txt

# mkdir, then install: -D is gnu's alone, and a mac or a bsd has no such flag
install: release
	mkdir -p "$(DESTDIR)$(BINDIR)" "$(DESTDIR)$(MANDIR)/man6"
	install -m 755 build/release/viquest "$(DESTDIR)$(BINDIR)/viquest"
	install -m 644 viquest.6 "$(DESTDIR)$(MANDIR)/man6/viquest.6"
	@[ -n "$(DESTDIR)" ] || case ":$$PATH:" in *":$(BINDIR):"*) ;; *) echo "viquest: it is at $(BINDIR)/viquest, and $(BINDIR) is not on your PATH. run it by that full name" ;; esac

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/viquest" "$(DESTDIR)$(MANDIR)/man6/viquest.6"

clean:
	rm -rf build viquest

.PHONY: all release static test lint smoke golden terms install uninstall clean FORCE
