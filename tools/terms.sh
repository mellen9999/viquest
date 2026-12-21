#!/bin/sh
# what the terminfo database says of every glass terminal it has a name for -- DEC's early line, wyse's, lear
# siegler's adm, televideo's, hazeltine's, the heathkit h19, hp's block-mode terminals: can the game be drawn
# on it (its cursor is placed with esc [, or with the one byte that means the same on an 8-bit line), and has
# it colour. test/terms.txt is this, recorded, and the tests hold viquest's reading of each name against it.
# needs ncurses (infocmp).
#   tools/terms.sh > test/terms.txt
set -eu
export LC_ALL=C
echo "# every glass terminal in the terminfo database ($(infocmp -V)), and what it says each can do."
echo "# colour: esc [ codes and colour. mono: esc [ codes, no colour. none: no esc [ codes. tools/terms.sh records this"
echo "# then its line drawing set. lines: the vt100's own, letter for letter. chars: one of its own. nothing: none is named"
# names with a + are pieces other entries are built from, not terminals
for dir in $(infocmp -D); do
  [ -d "$dir" ] && find "$dir" \( -type f -o -type l \)
done | sed 's|.*/||' | grep -E '^((dec-)?vt[0-9]|wy|adm|tvi|hz|hazel|h19|hp|teleray)' | grep -vF + | sort -u | while read -r name; do
  entry=$(infocmp -1 "$name")
  cup=$(printf '%s\n' "$entry" | sed -n 's/^	cup=//p')
  colours=$(printf '%s\n' "$entry" | sed -n 's/^	colors#\(.*\),$/\1/p')
  case $(printf '%s\n' "$entry" | sed -n 's/^	acsc=//p') in
    *jj*kk*ll*mm*qq*tt*uu*vv*ww*xx*'~~'*) set=' lines' ;;
    '') set= ;;
    *) set=' chars' ;;
  esac
  case $cup in
    '\E['* | '%i\E['* | '\233'* | '%i\233'*) [ "$((${colours:-0}))" -ge 8 ] && echo "$name colour$set" || echo "$name mono$set" ;;
    *) echo "$name none$set" ;;
  esac
done
