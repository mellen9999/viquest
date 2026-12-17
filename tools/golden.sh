#!/bin/sh
# remake test/golden.txt: real vim's answers to every case in test/golden_hand.txt plus two hundred and fifty thousand
# random ones from the test binary (same seed every time, so the same cases).
# <F5> in a case stands before typed text, see tools/golden.lua.
# uses the command in VIQUEST_NVIM if set (an nvim in a container: tools/oracle.Dockerfile), else nvim here if
# there is one, else the machine named by VIQUEST_ORACLE over ssh.
# nothing is written on that machine: the script goes in on stdin, the answers come back on stdout.
# with VIQUEST_SEED set nothing is remade: vim is asked that seed's random cases, which it was never asked before,
# the engine is held to its answers, and they are thrown away. a way to look for what the kept cases miss.
# with VIQUEST_ASK set to a file of cases, vim is asked those the same way, and its answers are shown as well:
# keys, text, cursor. tools/shrink.sh makes a case the two answer differently as short as it will go.
set -eu
cd "$(dirname "$0")/.."
if [ -z "${VIQUEST_NVIM:-}" ] && ! command -v nvim >/dev/null 2>&1 && [ -z "${VIQUEST_ORACLE:-}" ]; then
  echo "golden: no vim to ask. install nvim here, or set VIQUEST_NVIM to a command that runs one (see tools/oracle.Dockerfile), or VIQUEST_ORACLE to a machine that has one and that ssh reaches" >&2
  exit 1
fi
oracle() {
  if [ -n "${VIQUEST_NVIM:-}" ]; then timeout 900 $VIQUEST_NVIM --clean --headless -l -
  elif command -v nvim >/dev/null 2>&1; then timeout 900 nvim --clean --headless -l -
  else timeout 900 ssh -o BatchMode=yes -o ConnectTimeout=10 "$VIQUEST_ORACLE" 'nvim --clean --headless -l -'
  fi
}
cases=test/golden.cases.tmp
seed=${VIQUEST_SEED:-}
ask=${VIQUEST_ASK:-}
if [ -n "$seed" ]; then build/debug/viquest-test cases "${VIQUEST_CASES:-250000}" "$seed" > "$cases"
elif [ -n "$ask" ]; then cat "$ask" > "$cases"
else { cat test/golden_hand.txt; build/debug/viquest-test cases "${VIQUEST_CASES:-250000}"; } > "$cases"
fi
{ printf 'local cases = [==[\n'; cat "$cases"; printf ']==]\n'; cat tools/golden.lua; } | oracle > test/golden.txt.tmp
want=$(grep -vc '^#' "$cases")
rm -f "$cases"
# vim's last line says it reached the last case, and how many answers it could not write down
left=$(tail -n 1 test/golden.txt.tmp | sed -n 's/^# left out \([0-9][0-9]*\)$/\1/p')
[ -n "$left" ] || { echo "golden: vim stopped before the last case" >&2; exit 1; }
sed '$d' test/golden.txt.tmp > test/golden.txt.tmp2
mv test/golden.txt.tmp2 test/golden.txt.tmp
got=$(wc -l < test/golden.txt.tmp)
[ "$want" = "$((got + left))" ] || { echo "golden: asked $want cases, vim answered $got and left out $left" >&2; exit 1; }
if [ -n "$seed$ask" ]; then
  [ -z "$ask" ] || awk -F'\t' '{ printf "%-44s %s  %s\n", $3, $4, $5 }' test/golden.txt.tmp
  said=$(build/debug/viquest-test golden test/golden.txt.tmp | grep -a '^FAIL\|^golden' | head -40)
  rm -f test/golden.txt.tmp
  printf '%s\n' "$said"
  case $said in *FAIL*) exit 1 ;; esac
  exit 0
fi
mv test/golden.txt.tmp test/golden.txt
echo "golden: $got cases answered by vim"
