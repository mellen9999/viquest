#!/bin/sh
# cut a release: prove the tree, build the one static binary from the commit, tag it, push, publish on github.
#   tools/release.sh X.Y.Z [NOTES-FILE]
# needs docker, gh (logged in), a clean tree on the commit main is on, a Makefile that already says X.Y.Z,
# and a remote named origin.
# nothing leaves this machine until every check has passed. if a later step fails (the network, say), run it
# again: a tag that is already on this commit is kept, and the release is filled in. after it: tools/aur.sh
set -eu
cd "$(dirname "$0")/.."
fail() {
  echo "release: $1" >&2
  exit 1
}
[ "$#" -ge 1 ] && [ "$#" -le 2 ] || fail "usage: tools/release.sh X.Y.Z [NOTES-FILE]"
ver=$1
notes=${2:-}
case "$ver" in "" | *[!0-9.]* | *..* | .* | *.) fail "that isn't a version: $ver" ;; esac
[ -z "$notes" ] || [ -r "$notes" ] || fail "can't read the notes file: $notes"
have=$(sed -n 's/^VERSION := //p' Makefile)
[ "$have" = "$ver" ] || fail "the Makefile says $have: set VERSION := $ver there and commit it first"
[ -z "$(git status --porcelain)" ] || fail "the tree has changes that aren't committed"
git remote get-url origin >/dev/null 2>&1 || fail "no remote named origin to push to"
command -v docker >/dev/null || fail "needs docker, to build the static binary"
command -v gh >/dev/null || fail "needs gh, to publish the release"
gh auth status >/dev/null 2>&1 || fail "gh is not logged in: gh auth login"
head=$(git rev-parse HEAD)
# the commit main is on, whatever branch or worktree this is run from: main is what gets pushed
[ "$head" = "$(git rev-parse -q --verify refs/heads/main || true)" ] || fail "a release is cut from the commit main is on: land this on main first"
tagged=$(git rev-parse -q --verify "refs/tags/v$ver^{commit}" || true)
[ -z "$tagged" ] || [ "$tagged" = "$head" ] || fail "the tag v$ver is already on another commit ($tagged)"

# the notes: the file given, else what changed since the release before. the first release has none before it
dist=build/dist
rm -rf "$dist"
mkdir -p "$dist"
if [ -n "$notes" ]; then
  cp "$notes" "$dist/notes"
else
  prev=$(git describe --tags --abbrev=0 --exclude "v$ver" HEAD 2>/dev/null || true)
  [ -n "$prev" ] || fail "no release before this one to list changes from: give a notes file"
  git log --format='- %s' "$prev..HEAD" > "$dist/notes"
fi

make -s lint
make -s test
make -s smoke

# built from the commit, not from this directory: what git archive gives is what the tag will hold.
# musl and static-pie, so the one file runs on any linux of this machine's kind.
# the host's network: a firewalled box often gives docker's own bridge no way out
bin=viquest-$(uname -m)-linux
git archive --format=tar HEAD | docker run --rm -i --network host -v "$PWD/$dist":/out alpine:3.20 sh -euc '
  apk add --no-cache build-base >/dev/null
  mkdir /s
  tar x -C /s
  cd /s
  make -s static CC=gcc CFLAGS="-O2 -fPIE" LDFLAGS="-static-pie"
  strip viquest
  ./viquest --selfcheck
  cp viquest "/out/$1"
  chown "$(stat -c %u:%g /out)" "/out/$1"
' sh "$bin"
[ -s "$dist/$bin" ] || fail "the static build left no binary"
"$dist/$bin" --version | grep -q "^viquest $ver $(printf %.7s "$head")\$" || fail "the binary does not say it is $ver from this commit: $("$dist/$bin" --version)"
(cd "$dist" && sha256sum "$bin" > "$bin.sha256")

# from here on it is public
[ -n "$tagged" ] || git tag -a "v$ver" -m "viquest $ver"
git push origin main "v$ver"
if gh release view "v$ver" >/dev/null 2>&1; then
  gh release upload "v$ver" "$dist/$bin" "$dist/$bin.sha256" --clobber
else
  gh release create "v$ver" "$dist/$bin" "$dist/$bin.sha256" --verify-tag --title "viquest $ver" --notes-file "$dist/notes"
fi
echo "done: viquest $ver is out, with $bin beside it. next: tools/aur.sh"
