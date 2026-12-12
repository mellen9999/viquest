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
no "build stamps that change between identical builds" \
  grep -nE '__DATE__|__TIME__|__TIMESTAMP__' -r src
for f in tools/*.sh .githooks/pre-commit; do
  sh -n "$f" || bad=1
done
[ "$bad" = 0 ] && echo "lint: ok"
exit "$bad"
