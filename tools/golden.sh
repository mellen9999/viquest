#!/bin/sh
# remake test/golden.txt: real vim's answers to every case in test/golden_hand.txt plus two hundred and twenty thousand
# random ones from the test binary (same seed every time, so the same cases).
# <F5> in a case stands before typed text, see tools/golden.lua.
# uses the command in VIQUEST_NVIM if set (an nvim in a container, say), else nvim here if there is one,
# else on the machine named by VIQUEST_ORACLE (default: titan) over ssh.
# nothing is written on that machine: the script goes in on stdin, the answers come back on stdout.
set -eu
cd "$(dirname "$0")/.."
oracle() {
  if [ -n "${VIQUEST_NVIM:-}" ]; then timeout 900 $VIQUEST_NVIM --clean --headless -l -
  elif command -v nvim >/dev/null 2>&1; then timeout 900 nvim --clean --headless -l -
  else timeout 900 ssh -o BatchMode=yes -o ConnectTimeout=10 "${VIQUEST_ORACLE:-titan}" 'nvim --clean --headless -l -'
  fi
}
cases=test/golden.cases.tmp
{ cat test/golden_hand.txt; build/debug/viquest-test cases "${VIQUEST_CASES:-220000}"; } > "$cases"
{ printf 'local cases = [==[\n'; cat "$cases"; printf ']==]\n'; cat tools/golden.lua; } | oracle > test/golden.txt.tmp
want=$(grep -vc '^#' "$cases")
rm -f "$cases"
got=$(wc -l < test/golden.txt.tmp)
[ "$want" = "$got" ] || { echo "golden: asked $want cases, vim answered $got" >&2; exit 1; }
mv test/golden.txt.tmp test/golden.txt
echo "golden: $got cases answered by vim"
