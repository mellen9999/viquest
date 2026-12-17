#!/bin/sh
# drives the real binary in its own private tmux server and checks what lands on the screen.
# usage: tools/smoke.sh [binary]
set -eu
cd "$(dirname "$0")/.."
BIN=${1:-build/debug/viquest}
for tool in tmux pkill; do
  command -v "$tool" >/dev/null || { echo "smoke: needs $tool, and it is not installed" >&2; exit 2; }
done
STATE=$(mktemp -d)
S="tmux -S $STATE/tmux" # a server of its own, on a socket of its own: no other tmux is touched, and none has to be allowed
trap 'rm -rf "$STATE"' EXIT
n=0
fail() { echo "smoke FAIL: $1" >&2; $S capture-pane -p -t s >&2 2>/dev/null || true; $S kill-server 2>/dev/null || true; exit 1; }
start() { # cols rows [VAR=value...]
  cols=$1; rows=$2; shift 2
  $S kill-server 2>/dev/null || true
  sleep 0.3
  $S new-session -d -x "$cols" -y "$rows" -s s "env XDG_STATE_HOME=$STATE $* $BIN; echo EXITED \$?; sleep 60"
  await '[^[:space:]]' # the first frame. a key typed before it is lost: taking the terminal over throws away what was typed
}
await() { # a pattern: wait until the screen shows it, half a minute at most. a busy machine draws late, and a fixed nap is a guess
  i=0
  until $S capture-pane -p -t s 2>/dev/null | grep -q -- "$1" || [ "$i" -ge 150 ]; do sleep 0.2; i=$((i + 1)); done
}
keys() { $S send-keys -t s -l "$1"; sleep 0.3; }
enter() { $S send-keys -t s Enter; sleep 0.3; }
late() { i=$((i + 1)); [ "$i" -gt 50 ] || sleep 0.2; [ "$i" -le 50 ]; } # what must come is waited for, ten seconds at most
has() { n=$((n + 1)); i=0; until $S capture-pane -p -t s | grep -qF -- "$1"; do late || fail "$2 (wanted: $1)"; done; }
hasnt() { n=$((n + 1)); if $S capture-pane -p -t s | grep -qF -- "$1"; then fail "$2 (did not want: $1)"; fi; }
E=$(printf '\033')
drawn() { n=$((n + 1)); i=0; until $S capture-pane -p -e -t s | grep -q -- "$E\[[0-9;]*$1"; do late || fail "$2"; done; } # a style's last number and m, then the text it is on
cursor() { $S display-message -p -t s "$1"; }

UTF="LANG=en_US.UTF-8 TERM=xterm-256color"

start 60 20 $UTF
has "enter" "title at 60x20"
enter
has "the hut" "first room at 60x20"
has "┌" "box glyphs when the locale is utf-8"
n=$((n + 1))
[ "$(cursor '#{cursor_flag}')" = 0 ] || fail "with colour the hero is drawn, and the terminal's cursor stays off"
keys "kklll"
has "you found the boots" "the hut's chest"
enter
keys "jjllllllllll"
has "shade: w walks that in 1 key, not 12." "the shade names a shorter walk"
keys ":map"
enter
has "the map: surface" ":map shows the place"
enter
keys "ww"
has "the rat field" "walked through the hut door"
keys ":q"
enter
has "EXITED 0" ":q quits cleanly"
n=$((n + 1))
grep -q '^room hut .*chest' "$STATE/viquest/save" || fail "the save file records the hut's chest"

start 60 20 $UTF
has "go on" "a saved game offers to go on"
enter
has "the rat field" "going on wakes at the last door used"
keys ":q"
enter
printf 'junk\n' > "$STATE/viquest/save"
start 60 20 $UTF
has "start" "a damaged save starts fresh"
n=$((n + 1))
[ -f "$STATE/viquest/save.bad" ] || fail "a damaged save is set aside, not deleted"
keys "q"
rm -rf "$STATE/viquest"

for size in "75 35" "80 24" "94 31"; do
  start $size $UTF
  enter
  has "the hut" "first room at $size"
done

start 80 24 LANG=en_US.UTF-8 TERM=vt320
enter
has "the hut" "plays on a vt320"
# tmux only wears the name: asked, it says it reads utf-8, and is drawn in it. real glass is test/pty.c's
has "┌" "a vt320 by name that reads utf-8 is not drawn with box glyphs"
# no colour there, so the marks say it: what hurts is in reverse, what is open or yours to take is underlined,
# and the hero is the terminal's own cursor
drawn "7mhay" "vt320: the hay, a thing to cut, is not in reverse"
has "highlighted" "vt320: the first room does not say what its one mark means"
drawn "4m\[chest\]" "vt320: the chest is not underlined"
drawn "4m>" "vt320: the open door is not underlined"
n=$((n + 1))
if $S capture-pane -p -e -t s | grep -q "$E\[[0-9;]*3[1-6]m"; then fail "a vt320 was sent a colour"; fi
n=$((n + 1))
[ "$(cursor '#{cursor_flag}')" = 1 ] || fail "vt320: the cursor is off, and there it is the hero"
n=$((n + 1))
# the hero's column, in cells: the frame's glyphs are several bytes each, and an awk that is not gawk counts bytes.
# with every byte that only carries one on dropped, each cell is one byte to any awk
at=$($S capture-pane -p -t s | LC_ALL=C tr -d '\200-\277' | LC_ALL=C awk '{ i = index($0, "@"); if (i) { print i - 1 "," NR - 1; exit } }')
[ "$(cursor '#{cursor_x},#{cursor_y}')" = "$at" ] || fail "vt320: the cursor is at $(cursor '#{cursor_x},#{cursor_y}'), the hero at $at"
keys "kklll"
enter
keys "www"
has "highlighted things bite" "vt320: the rat field names no colour"
drawn "7mr" "vt320: a rat is not in reverse"
keys ":q"
enter
has "EXITED 0" "vt320: :q quits cleanly"
rm -rf "$STATE/viquest"

start 80 24 LANG=C TERM=linux
enter
has "+--" "ascii frame when the locale is not utf-8"

start 80 24 $UTF NO_COLOR=1
enter
has "┌" "NO_COLOR keeps the box glyphs: no colour is not no utf-8"
drawn "7mhay" "NO_COLOR: the hay is not in reverse"
n=$((n + 1))
if $S capture-pane -p -e -t s | grep -q "$(printf '\033')\[[0-9;]*3[1-6]m"; then fail "NO_COLOR still sent colour"; fi

start 50 15 $UTF
has "needs 60x20" "too-small message"
if $S resize-window -t s -x 90 -y 30 2>/dev/null; then
  has "enter" "redraws after the terminal grows"
else # a tmux from before 2.9
  echo "smoke: this tmux cannot resize a window, so that one check is left to make test" >&2
fi

start 80 24 $UTF
enter
pkill -HUP -P "$($S list-panes -t s -F '#{pane_pid}')" || fail "could not signal the game"
sleep 0.5
has "EXITED 0" "hangup exits cleanly"
hasnt "the hut" "hangup leaves the alternate screen"

$S kill-server 2>/dev/null || true

n=$((n + 1))
# the whole game, typed into the real binary: every replay line from the data, then the last card
start 60 20 $UTF
grep '^replay ' data/90-replay.scr | cut -d' ' -f2- | while IFS= read -r line; do
  while [ -n "$line" ]; do
    case $line in
      "<CR>"*) $S send-keys -t s Enter </dev/null; line=${line#"<CR>"} ;;
      "<Esc>"*) $S send-keys -t s Escape </dev/null; line=${line#"<Esc>"} ;;
      "<Space>"*) $S send-keys -t s -l ' ' </dev/null; line=${line#"<Space>"} ;;
      "<C-v>"*) $S send-keys -t s C-v </dev/null; line=${line#"<C-v>"} ;;
      ";"*) $S send-keys -t s -l '\;' </dev/null; line=${line#?} ;; # tmux reads a bare ; as its own separator
      *) rest=${line#?}; $S send-keys -t s -l -- "${line%"$rest"}" </dev/null; line=$rest ;;
    esac
  done
done
await "the sky"
has "the sky" "the replay, typed by hand, reaches the last screen"
# the control keys the game teaches, typed for real. every other test hands keys straight to the engine,
# so a terminal that throws one away passes them all. here the hero holds every item, and each key must show
ctl() { $S send-keys -t s "$1"; sleep 0.3; }
keys "ozqz"; ctl Escape
keys "I"; ctl C-t; ctl Escape; keys '$'
has "··zq" "ctrl-t pushes the row right while writing"
keys "I"; ctl C-d; ctl Escape; keys '$'
hasnt "··zq" "ctrl-d pulls the row back while writing"
keys "A"; ctl Tab; keys "y"; ctl Escape; keys "0"
has "qz·····y" "tab writes blanks to the next eighth column"
keys '$/land'; enter; ctl C-o; keys "x"
has "whole·land" "ctrl-o goes back to where the leap began"
hasnt "·····y" "and the cut after it lands there"
ctl Tab; keys "x"
has "whole·and·lies" "tab (ctrl-i) goes on along the leaps again"
keys ":q"
enter
has "EXITED 0" "and quits cleanly after it"
n=$((n + 1))
grep -q '^ended$' "$STATE/viquest/save" || fail "the save remembers the game was finished"
rm -rf "$STATE/viquest"

start 80 24 $UTF HOME=/nonexistent XDG_STATE_HOME=/proc/nowhere
enter
has "save failed" "a save that cannot be written is a notice, not a crash"
keys "kklll"
enter
keys "www"
has "the rat field" "and the game goes on"
$S kill-server 2>/dev/null || true
rm -rf "$STATE/viquest"

rc=0
"$BIN" </dev/null >/dev/null 2>&1 || rc=$?
[ "$rc" = 2 ] || { echo "smoke FAIL: no terminal should exit 2, got $rc" >&2; exit 1; }
n=$((n + 1))
"$BIN" --version | grep -q '^viquest [0-9]' || { echo "smoke FAIL: --version" >&2; exit 1; }
for flag in --help -h; do
  n=$((n + 1))
  "$BIN" "$flag" | grep -q -- '--selfcheck' || { echo "smoke FAIL: $flag did not print the help" >&2; exit 1; }
  n=$((n + 1))
  if "$BIN" "$flag" | grep -q '.\{80\}'; then echo "smoke FAIL: $flag prints a line too wide for a screen of 80" >&2; exit 1; fi
done
n=$((n + 1))
rc=0
"$BIN" --nonsense >/dev/null 2>&1 || rc=$?
[ "$rc" = 2 ] || { echo "smoke FAIL: a flag it does not know should exit 2, got $rc" >&2; exit 1; }
n=$((n + 1)) # a slip of the hand is named, where errors go, and the help comes after it: a script that reads the output gets none
"$BIN" --nonsense 2>&1 >/dev/null | head -n 1 | grep -q -- '--nonsense' || { echo "smoke FAIL: a flag it does not know is not named first" >&2; exit 1; }
n=$((n + 1))
[ -z "$("$BIN" --nonsense 2>/dev/null)" ] || { echo "smoke FAIL: a flag it does not know prints to the output" >&2; exit 1; }
n=$((n + 1))
if "$BIN" --nonsense 2>&1 | grep -q '.\{80\}'; then echo "smoke FAIL: a flag it does not know prints a line too wide for a screen of 80" >&2; exit 1; fi
n=$((n + 1))
"$BIN" --selfcheck | grep -q 'selfcheck: ok' || { echo "smoke FAIL: --selfcheck" >&2; exit 1; }

echo "smoke: $n checks passed ($BIN)"
