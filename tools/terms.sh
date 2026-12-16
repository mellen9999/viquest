#!/bin/sh
# what the terminfo database says of every DEC and wyse terminal it has a name for: can the game be drawn on it
# (its cursor is placed with esc [, or with the one byte that means the same on an 8-bit line), and has it
# colour. test/terms.txt is this, recorded, and the tests hold viquest's reading of each name against it.
# needs ncurses (infocmp).
#   tools/terms.sh > test/terms.txt
set -eu
export LC_ALL=C
echo "# every DEC and wyse terminal in the terminfo database ($(infocmp -V)), and what it says each can do."
echo "# colour: esc [ codes and colour. mono: esc [ codes, no colour. none: no esc [ codes. tools/terms.sh records this"
# names with a + are pieces other entries are built from, not terminals
for dir in $(infocmp -D); do
  [ -d "$dir" ] && find "$dir" \( -type f -o -type l \)
done | sed 's|.*/||' | grep -E '^((dec-)?vt[0-9]|wy)' | grep -vF + | sort -u | while read -r name; do
  entry=$(infocmp -1 "$name")
  cup=$(printf '%s\n' "$entry" | sed -n 's/^	cup=//p')
  colours=$(printf '%s\n' "$entry" | sed -n 's/^	colors#\(.*\),$/\1/p')
  case $cup in
    '\E['* | '%i\E['* | '\233'* | '%i\233'*) [ "$((${colours:-0}))" -ge 8 ] && echo "$name colour" || echo "$name mono" ;;
    *) echo "$name none" ;;
  esac
done
