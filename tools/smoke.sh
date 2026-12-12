#!/bin/sh
# drives the real binary in its own private tmux server and checks what lands on the screen.
# usage: tools/smoke.sh [binary]
set -eu
cd "$(dirname "$0")/.."
BIN=${1:-build/debug/viquest}
S="tmux -L vqsmoke-$$"
n=0
fail() { echo "smoke FAIL: $1" >&2; $S capture-pane -p -t s 2>/dev/null >&2 || true; $S kill-server 2>/dev/null || true; exit 1; }
start() { # cols rows [VAR=value...]
  cols=$1; rows=$2; shift 2
  $S kill-server 2>/dev/null || true
  sleep 0.3
  $S new-session -d -x "$cols" -y "$rows" -s s "env $* $BIN; echo EXITED \$?; sleep 60"
  sleep 0.5
}
keys() { $S send-keys -t s -l "$1"; sleep 0.3; }
enter() { $S send-keys -t s Enter; sleep 0.3; }
has() { n=$((n + 1)); $S capture-pane -p -t s | grep -qF -- "$1" || fail "$2 (wanted: $1)"; }
hasnt() { n=$((n + 1)); if $S capture-pane -p -t s | grep -qF -- "$1"; then fail "$2 (did not want: $1)"; fi; }

UTF="LANG=en_US.UTF-8 TERM=xterm-256color"

start 60 20 $UTF
has "enter" "title at 60x20"
enter
has "the hut" "first room at 60x20"
has "┌" "box glyphs when the locale is utf-8"
keys "jjllllll"
has "the rat field" "walked through the hut door"
has "gold" "the hut par medal"
keys ":q"
enter
has "EXITED 0" ":q quits cleanly"

for size in "75 35" "80 24" "94 31"; do
  start $size $UTF
  enter
  has "the hut" "first room at $size"
done

start 80 24 LANG=en_US.UTF-8 TERM=vt320
enter
has "the hut" "plays on a vt320"
n=$((n + 1))
if $S capture-pane -p -t s | LC_ALL=C grep -q '[^ -~]'; then fail "vt320 got non-ascii bytes"; fi
has "+--" "ascii frame on a vt320"

start 80 24 LANG=C TERM=linux
enter
has "+--" "ascii frame when the locale is not utf-8"

start 80 24 $UTF NO_COLOR=1
enter
n=$((n + 1))
if $S capture-pane -p -e -t s | grep -q "$(printf '\033')\[[0-9;]*3[1-6]m"; then fail "NO_COLOR still sent colour"; fi

start 50 15 $UTF
has "needs 60x20" "too-small message"
$S resize-window -t s -x 90 -y 30
sleep 0.5
has "enter" "redraws after the terminal grows"

start 80 24 $UTF
enter
pkill -HUP -P "$($S list-panes -t s -F '#{pane_pid}')" || fail "could not signal the game"
sleep 0.5
has "EXITED 0" "hangup exits cleanly"
hasnt "the hut" "hangup leaves the alternate screen"

$S kill-server 2>/dev/null || true

n=$((n + 1))
rc=0
"$BIN" </dev/null >/dev/null 2>&1 || rc=$?
[ "$rc" = 2 ] || { echo "smoke FAIL: no terminal should exit 2, got $rc" >&2; exit 1; }
n=$((n + 1))
"$BIN" --version | grep -q '^viquest [0-9]' || { echo "smoke FAIL: --version" >&2; exit 1; }
n=$((n + 1))
"$BIN" --selfcheck | grep -q 'selfcheck: ok' || { echo "smoke FAIL: --selfcheck" >&2; exit 1; }

echo "smoke: $n checks passed ($BIN)"
