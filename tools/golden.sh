#!/bin/sh
# remake test/golden.txt: real vim's answers to every case in test/golden_cases.txt.
# uses nvim here if there is one, else on the machine named by VIQUEST_ORACLE (default: titan) over ssh.
# nothing is written on that machine: the script goes in on stdin, the answers come back on stdout.
set -eu
cd "$(dirname "$0")/.."
oracle() {
  if command -v nvim >/dev/null 2>&1; then nvim --clean --headless -l -
  else ssh -o BatchMode=yes -o ConnectTimeout=10 "${VIQUEST_ORACLE:-titan}" 'nvim --clean --headless -l -'
  fi
}
{ printf 'local cases = [==[\n'; cat test/golden_cases.txt; printf ']==]\n'; cat tools/golden.lua; } | oracle > test/golden.txt.tmp
want=$(grep -vc '^#' test/golden_cases.txt)
got=$(wc -l < test/golden.txt.tmp)
[ "$want" = "$got" ] || { echo "golden: asked $want cases, vim answered $got" >&2; exit 1; }
mv test/golden.txt.tmp test/golden.txt
echo "golden: $got cases answered by vim"
