#!/bin/sh
# a case vim and the engine answer differently, made as short as it will go: its keys are dropped one command at
# a time, the latest first, for as long as the two still differ.
#   tools/shrink.sh 'TEXT<tab>ROW,COL<tab>KEYS'
# the three parts stand in the FAIL line that make golden prints with VIQUEST_SEED set: [TEXT] at ROW,COL keys [KEYS].
# vim is found as tools/golden.sh finds it.
set -eu
cd "$(dirname "$0")/.."
case=${1:?shrink: give it one case: text, a tab, row and column, a tab, the keys}
tab=$(printf '\t')
text=${case%%"$tab"*}
rest=${case#*"$tab"}
pos=${rest%%"$tab"*}
keys=${rest#*"$tab"}
tmp=test/shrink.tmp
trap 'rm -f "$tmp"' EXIT
while :; do
  n=$(printf '%s\n' "$keys" | awk '{ print NF }')
  [ "$n" -gt 1 ] || break
  : > "$tmp"
  for i in $(seq "$n" -1 1); do
    printf '%s\t%s\t' "$text" "$pos" >> "$tmp"
    printf '%s\n' "$keys" | awk -v i="$i" '{ s = ""; for (k = 1; k <= NF; k++) if (k != i) s = s (s == "" ? "" : " ") $k; print s }' >> "$tmp"
  done
  next=$(VIQUEST_ASK=$tmp tools/golden.sh | sed -n 's/^FAIL.* keys \[\(.*\)\]: vim \[.*/\1/p' | head -n 1) || true
  [ -n "$next" ] || break
  keys=$next
  echo "  $keys"
done
printf '%s\t%s\t%s\n' "$text" "$pos" "$keys"
