#!/bin/sh
# rules the compiler does not check. each one prints what broke it.
set -eu
cd "$(dirname "$0")/.."
bad=0
no() { # description, then a grep that must find nothing
  what=$1; shift
  if "$@"; then echo "lint: $what" >&2; bad=1; fi
}
no "the core includes a platform header (it must stay pure: keys in, picture out)" \
  grep -nE '#include <(termios|unistd|signal|poll|fcntl|errno|time|dirent|sys/)' src/core/*.c src/core/*.h
no "the core does io or allocates" \
  grep -nE '\b(printf|fprintf|puts|fputs|fopen|fwrite|putchar|getenv|exit|malloc|calloc|free)[[:space:]]*\(' src/core/*.c
no "the core writes escape codes (only src/tty/out.c and term.c may)" \
  grep -nE '\\x1b|\\033' src/core/*.c src/core/*.h
no "a colour outside ansi 0-7 (no 256-colour, no truecolour, no brights)" \
  grep -nE '\[(38|48)[;:]|\[(9|10)[0-7]m' src/tty/*.c
no "data is not plain printable ascii" \
  env LC_ALL=C grep -nE '[^ -~]' data/*.scr
no "a room's words write a control key as ^ and a letter. ^ is a key of its own there, so that reads as two keys: write ctrl-v" \
  grep -nE '^(say|mono|hint|then) .*\^[A-Z]' data/*.scr
no "a room's words name a colour or an underline, and no mono line follows to say it for a screen with no colour" \
  awk 'FNR == 1 { want = 0 }
       want && $1 != "mono" { print FILENAME ": " said; bad = 1 }
       { want = $1 == "say" && $0 ~ /[^a-z](red|green|yellow|blue|magenta|cyan|underlined)([^a-z]|$)/; said = $0 }
       END { exit !bad }' data/*.scr
no "a function that gives nothing back returns a value all the same: gcc and clang let it by, the c standard does not" \
  grep -nE 'return \(void\)' -r src
no "build stamps that change between identical builds" \
  grep -nE '__DATE__|__TIME__|__TIMESTAMP__' -r src
# the tests hand keys straight to the game, so only this sees a control key the terminal never lets through
for k in $(grep -oE 'K_(CTRL_[A-Z]|TAB)' src/core/cell.h | sort -u); do
  grep -qw "$k" src/tty/term.c || { echo "lint: the game has $k (src/core/cell.h) and src/tty/term.c never hands it over: that key would do nothing" >&2; bad=1; }
done
# the optimiser sees what the debug build cannot (a format that may not fit, a value that may not be set),
# and the release and xos builds run it. so no file may warn at -O2 either
for f in src/core/*.c src/tty/*.c; do
  ${CC:-cc} -std=c11 -D_DEFAULT_SOURCE -Isrc/core -DVIQUEST_VERSION='"lint"' -DVIQUEST_COMMIT='"lint"' \
    -Wall -Wextra -Wshadow -Wvla -Wstrict-prototypes -O2 -Werror -c -o /dev/null "$f" || bad=1
done
# what one compiler lets through another stops at: two changes to one value in one list, which gcc reckons in its
# own order and says nothing. so where clang is at hand too, every file must pass it, the tests among them
if command -v clang >/dev/null 2>&1; then
  for f in src/core/*.c src/tty/*.c test/*.c; do
    clang -std=c11 -D_DEFAULT_SOURCE -Isrc/core -Isrc/tty -DVIQUEST_VERSION='"lint"' -DVIQUEST_COMMIT='"lint"' \
      -Wall -Wextra -Wshadow -Wvla -Wstrict-prototypes -Werror -fsyntax-only "$f" || bad=1
  done
fi
for f in tools/*.sh .githooks/pre-commit; do
  sh -n "$f" || bad=1
done
[ "$bad" = 0 ] && echo "lint: ok"
exit "$bad"
