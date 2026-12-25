#!/bin/bash
# setup-maiden.sh: build maiden (github.com/monome/maiden: the editor, REPLs and script catalog in
# the browser) next to this repository, in ../deps-linux/maiden, at the version norns-run is
# tested with. cmake --install then installs it, and norns-run starts it if it is there.
#
# needs: zig 0.17.1, node and npm (yarn 4, which maiden's web app pins, comes from npm into
# ../deps-linux/yarn-<version>), git
#
# usage: linux/setup-maiden.sh [maiden source dir]
set -eu
REPO="$(cd "$(dirname "$0")/.." && pwd)"
DEPS="$(dirname "$REPO")/deps-linux"
M="${1:-$DEPS/maiden}"
REV=3564d00434e53e2b1f5b9e9097a2b227f2d52d8f # 2026-12-10, maiden 0.6.0
YARN_VERSION=4.19.0

command -v zig >/dev/null || { echo "setup-maiden: zig not found (pacman -S zig)"; exit 1; }
command -v npm >/dev/null || { echo "setup-maiden: npm not found (pacman -S npm)"; exit 1; }

[ -d "$M/.git" ] || git clone https://github.com/monome/maiden.git "$M"
git -C "$M" fetch -q origin 2>/dev/null || true
git -C "$M" checkout -q "$REV"

echo "== maiden: the server (zig)"
(cd "$M/backend" && zig build -Doptimize=ReleaseSafe -Dversion="$(git -C "$M" describe --tags --always)-linux" \
    -Dcompile-time="$(date -u +%Y-%m-%dT%H:%M)")

echo "== maiden: the web app (yarn $YARN_VERSION)"
Y="$DEPS/yarn-$YARN_VERSION"
# installed from outside the web app: npm refuses to run in it (its devEngines ask for yarn)
[ -x "$Y/node_modules/.bin/yarn" ] || (cd / && npm install -s --prefix "$Y" "@yarnpkg/cli-dist@$YARN_VERSION")
(cd "$M/web" && "$Y/node_modules/.bin/yarn" install && "$Y/node_modules/.bin/yarn" build)

echo "setup-maiden: built $M/backend/zig-out/bin/maiden and $M/web/build."
echo "linux/run.sh starts it from there; cmake --install build-linux installs it (configure again first)."
