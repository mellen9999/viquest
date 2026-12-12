#!/bin/sh
# put the committed game on another machine and prove it runs there.
#   tools/ship.sh titan
# the machine needs ssh, cc and make. the source goes to ~/src/viquest there, is built there
# (so it fits that machine, a phone included), and `viquest` lands in its PATH.
set -eu
cd "$(dirname "$0")/.."
host=${1:?usage: tools/ship.sh HOST}
sha=$(git rev-parse --short HEAD)
git archive HEAD | ssh -o BatchMode=yes "$host" 'rm -rf ~/src/viquest && mkdir -p ~/src/viquest && tar x -C ~/src/viquest'
# termux has no ~/.local/bin in PATH: its own prefix is the place there
ssh -o BatchMode=yes "$host" "cd ~/src/viquest && make -s install COMMIT=$sha PREFIX=\"\${PREFIX:-\$HOME/.local}\" && viquest --version && viquest --selfcheck"
