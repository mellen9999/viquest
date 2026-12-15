#!/bin/sh
# put the committed game on another machine and prove it runs there.
#   tools/ship.sh HOST      (a name ssh knows)
# the machine needs ssh, cc and make. the source goes to ~/src/viquest there, is built there
# (so it fits that machine, a phone included), and `viquest` lands in its PATH.
set -eu
cd "$(dirname "$0")/.."
host=${1:?usage: tools/ship.sh HOST}
sha=$(git rev-parse --short HEAD)
git archive HEAD | ssh -o BatchMode=yes "$host" 'rm -rf ~/src/viquest && mkdir -p ~/src/viquest && tar x -C ~/src/viquest'
# termux has no ~/.local/bin in PATH: its own prefix is the place there
# the installed binary is run by its path: a shell that ssh starts may not have it in PATH yet
ssh -o BatchMode=yes "$host" "cd ~/src/viquest && p=\"\${PREFIX:-\$HOME/.local}\" && make -s install COMMIT=$sha PREFIX=\"\$p\" && \"\$p/bin/viquest\" --version && \"\$p/bin/viquest\" --selfcheck"
